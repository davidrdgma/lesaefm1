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
#include "easel_pattern.h"             /* the pattern sequencer */
#include "easel_pbank.h"                 /* the pattern bank (task 08) */
#include "easel_font.h"                /* EASEL Sans: the Complex Oscillator's faces (TeX Gyre Heros, fonts/NOTICE.md) */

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

/* The settings record (OBJ_SETTINGS, at 0xFC000): EASEL's own magic. The fm1-base template's ("TPL1", the same object,
 * place and layout) is what any firmware made from it leaves there, an octave or a wave of its own: read only when an
 * EASEL state is in the flash too (OBJ_PSTATE: EASEL's SAVE wrote both, before the magic changed), else the defaults.
 * Nothing written or erased for it: the next SAVE writes EASEL's */
#define SET_MAGIC 0x31534145u            /* "EAS1" */
#define SET_MAGIC_TPL 0x54504C31u        /* "TPL1": the template's (and EASEL's before) */
typedef struct {
    uint32_t magic;
    int8_t octave;                       /* -2 .. +2 */
    uint8_t wave;                        /* 0 sine, 1 triangle */
    uint8_t ble_off;                     /* Bluetooth switched off (REC held); 0, the default: on */
    uint8_t va;                          /* VOLTAGE ART: VA_SCOPE (0, also what older records hold here) .. VA_OFF */
} settings_t;
static settings_t set;
static uint8_t settings_legacy;          /* the record found was the template's magic (TPL1) */
enum { VA_SCOPE, VA_XY, VA_RANDOM, VA_ART, VA_OFF, VA_MODES };   /* VOLTAGE ART's visualisers, then off */
static uint8_t set_dirty;                /* changed since the last save: SAVE is lit */
static settings_t set_last;              /* (task 08) the record as the flash holds it (set_have): a SAVE that would write
                                          * the same bytes writes nothing (an erase silences the sound: none for nothing) */
static uint8_t set_have;

/* the app's writes to the store, each counted by object (the tests: what an action wrote, and only that) */
static uint32_t st_writes[OBJ_NOBJ];
static int app_store_save(uint32_t obj, const void *src, uint32_t len)
{
    if (obj < OBJ_NOBJ)
        st_writes[obj]++;
    return plat_store_save(obj, src, len);
}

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
static volatile uint32_t rnd_seed_val;   /* main loop -> audio: a preset's seed for the generator (its values held) */
static volatile uint8_t rnd_seed_req;
static volatile uint8_t rnd_freeze;      /* EXPERIMENT's FREEZE (main loop -> audio): no new random values drawn */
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
static volatile int32_t pulse_mode_i;    /* PULSER page K1: EASEL_PULSER_OFF.. */
static volatile int32_t pulse_per_i = 8; /* PULSER K2: PERIOD_MS index: 250 ms */
static volatile int32_t rnd_pitch_st;    /* UNCERTAINTY K2: random -> pitch, +- semitones, 0..24 */
static volatile int32_t rnd_tim_pct;     /* UNCERTAINTY K3: random -> timbre (fold), 0..100 % */
static volatile int32_t lpg1_src = SRC_ENV;       /* UNCERTAINTY K4: LPG 1's control source */
static volatile int32_t env_trig_src = TRIG_KEYS; /* PULSER K4: what strikes the envelope */
static volatile int32_t pulse_ext = EXT_OFF;      /* PULSER K3: note-ons trigger the pulser */
static volatile int32_t rnd_trig_src = TRIG_PULSE;/* UNCERTAINTY K1: what draws new random values */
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
 * pat_* table, the audio interrupt brings the matrix in line with it at each block (each field a single store). The
 * screen draws the table as a patch field (pf_*, with the screens). */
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
/* main loop: slot s's pair is held by a lower slot (it adds nothing): the matrix's rule (easel_matrix.c mx_dups) on
 * the table, so what is shown follows the table at once, not the interrupt's copy of it a block later */
static int pat_is_dup(const volatile int8_t *src, const volatile int8_t *dst, const volatile uint8_t *st, int32_t s)
{
    int32_t j;
    if (st[s] == PAT_EMPTY)
        return 0;
    for (j = 0; j < s; j++)
        if (st[j] != PAT_EMPTY && src[j] == src[s] && dst[j] == dst[s])
            return 1;
    return 0;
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
enum { SYNC_INT, SYNC_MIDI, SYNC_COUNT };    /* the master clock's SOURCE (task 07; SYNC before it: the same values) */
static const char *const SYNC_NAME[SYNC_COUNT] = {"INT", "MIDI"};
enum { ES_FREE, ES_CLOCK, ES_COUNT };          /* an engine's sync: its own time (as before task 07), or the master's */
static const char *const ES_NAME[ES_COUNT] = {"FREE", "CLOCK"};
#define PUL_DIV_N (CLK_DIV_N + 1)              /* the pulser's division when it follows: 0 the ARP's DIVISION, 1.. CLK_DIV */
#define MCLK_BPM_MIN 40
#define MCLK_BPM_MAX 240
#define PRESS_TAU 0.02f                  /* the pressure's smoothing, s */
#define ARP_SEED 0x5EA5ED01u
static volatile int32_t porta_i;         /* PERF K1 */
static volatile int32_t glide_i = 7;     /* K2: GLIDE_MS index: 200 ms */
static volatile int32_t press_bi;        /* K3: 0 UNI, 1 BI */
static volatile int32_t seq_cont;        /* K4: 0 QUANT, 1 CONT */
static volatile int32_t arp_i;           /* ARP: ALGO, EASEL_ARP_OFF.. */
static volatile int32_t sync_i;          /* CLOCK: ALGO, the master clock's SOURCE, SYNC_INT.. (parameter 46) */
static volatile int32_t div_i = 3;       /* ARP K2: CLK_DIV index: 1/16 */
static volatile int32_t arp_bpm = 120;   /* ARP K3: the arpeggiator's own tempo (FREE), 40..240 BPM */
static volatile int32_t arp_sync;        /* ARP K1: ES_FREE (its own TEMPO) / ES_CLOCK (the master's) */
static volatile int32_t mclk_bpm = 120;  /* CLOCK K1: the master clock's tempo (INT), 40..240 BPM */
static volatile int32_t pr_link;         /* (task 08) the preset's pattern: 0 none, 1..64 the bank's slot (SAVE AS K4) */
static volatile int32_t pr_follow;       /* SETTINGS K3, PATTERN RECALL: 0 SOUND ONLY, 1 SOUND + PATTERN */
static volatile int32_t ptn_sync;        /* CLOCK K2: the pattern sequencer's sync */
static volatile int32_t pul_sync;        /* CLOCK K3: the pulser's sync */
static volatile int32_t pul_div;         /* the pulser's PERIOD while it follows: 0 the ARP's DIVISION (as before task
                                          * 07: one division for both), 1.. its own (CLK_DIV[pul_div - 1]) */
#define ARP_BPM_MIN 40
#define ARP_BPM_MAX 240
static volatile uint8_t press_raw;       /* main loop -> audio: the held keys' highest pressure, 0..127 */
static float press_sm;                   /* audio: the pressure, smoothed, 0..1 */
static easel_glide_t glide;
static easel_arp_t arp;
static easel_clock_t clk;
static int32_t glide_note = NOTE_DEFAULT;   /* the note the glide heads for */
static int16_t arp_note = -1;            /* the arpeggiator's note sounding (-1: none) */
/* THE ARPEGGIATOR'S OWN CLOCK (v1.0): it steps on its own, never on the pulser (whose mode, period, triggers and matrix
 * PERIOD it does not read), nor on the pattern sequencer. INT: TEMPO (40..240 BPM) and DIVISION (the six, a step = the
 * division's ticks of a quarter at 24 a quarter): exact (a step is 60 x 44100 x ticks / (BPM x 24) samples, carried as a
 * rational: no drift), its steps placed at their sample in the block (the block cut there, as at a pulser's firing).
 * MIDI (SYNC): a step at each DIVISION of the MIDI clock (clk_fire: Start from the top, Stop holds, Continue; up to a
 * block of jitter, as the pulser's); no clock, no step (the note held while keys are). A new run (the first key with none
 * held) plays its first note at once and the next a step later. Its steps are note-ons for the envelope and the random
 * values (as the keys'), never the pulser's or the five-stage sequencer's (they keep to the keys' own note-ons). */
static uint32_t arp_acc;                 /* the time since its last step, in 1 / (BPM x 24) of a sample */
static easel_events_t aev;               /* its steps this block (empty when it does not sound: nothing changes) */
static volatile uint32_t arp_steps;      /* steps since boot, the first notes included (the tests: its timing) */
static uint32_t blk_t;                   /* samples rendered since boot: the clock's time base */
static uint8_t clk_fire;                 /* a MIDI clock firing in this block (placed at its start) */
/* THE MASTER CLOCK (task 07): one tempo for the engines set to CLOCK (ARP K1, CLOCK K2 and K3), from its SOURCE:
 *   INT   24 ticks a quarter at CLOCK's TEMPO, exact (a tick every 60 x 44100 / (BPM x 24) samples, the remainder
 *         carried as the arpeggiator's own clock does: no drift), each at its sample in the block (one a block at most:
 *         459 samples apart at 240 BPM). It always runs; it starts again (a tick at a block's first sample, a quarter's
 *         first) only when its source becomes INT, or for PLAY when no other engine follows it (ptn_start).
 *   MIDI  the MIDI clock's ticks (core/easel_clock: Start, Stop, Continue), at the block's start, as before task 07.
 * An engine on the clock steps on the ticks where its division's grid falls: the quarter's tick numbers that its ticks
 * divide (24, 12, 8, 6, 4, 3: all divide 24, so every engine's grid is in phase with the others' and with the beat).
 * Under MIDI each engine keeps the counter it had before task 07 (the arpeggiator the clock's own, `clk_fire`; the
 * pulser its own division's, or the arpeggiator's), so a migrated SYNC MIDI behaves, block for block, as it did.
 * MIDI clock lost (running, no tick for three ticks' time, 50 ms .. 1 s): the engines on it hold (no step, no firing, the
 * pattern silent), nothing falls back to INT; the keys still play (the arpeggio's note sounds only while keys are held). */
#define MC_NUM (60u * 44100u)            /* a tick, in 1 / (BPM x 24) of a sample */
static uint32_t mc_acc = MC_NUM;         /* INT: the time since the last tick, in those units (a tick due at boot) */
static uint8_t mc_ph;                    /* the next tick's place in its quarter, 0..23 */
static int16_t mc_at = -1;               /* INT: this block's tick, its sample (-1 none) */
static uint8_t mc_tph;                   /* and its place */
static uint8_t mc_was_midi;              /* the source at the last block */
static volatile uint8_t mc_restart;      /* start again at this block (ptn_start; the source back to INT) */
static volatile uint32_t mc_ticks;       /* the clock's ticks since boot (INT; MIDI's while running and the source) */
static volatile uint32_t mc_beats;       /* quarters begun since boot (the beat's lamp) */
static uint32_t mc_since;                /* MIDI: samples since the last tick */
static uint8_t mc_mt;                    /* MIDI: ticks in this block */
static volatile uint8_t clk_lost;        /* MIDI: running, but no tick for three ticks' time */
static uint8_t pul_ph, pul_fire;         /* MIDI: the pulser's own division's counter (as the clock's), its firing */
static int on_grid(uint32_t ph, uint32_t div)   /* tick place ph (0..23) is on the division's grid (no division) */
{
    while (ph >= div)
        ph -= div;
    return ph == 0u;
}
static uint32_t pul_div24(void)          /* the pulser's division when it follows, in ticks */
{
    int32_t d = clamp(pul_div, 0, PUL_DIV_N - 1);
    return d ? CLK_DIV[d - 1] : CLK_DIV[clamp(div_i, 0, CLK_DIV_N - 1)];
}
static uint32_t mc_bpm(void) { return (uint32_t)clamp(mclk_bpm, MCLK_BPM_MIN, MCLK_BPM_MAX); }
#ifdef PLAT_HOST
/* the tests' timing record (host only: no RAM of the device's), by kind (0 the master's tick, 1 an arpeggio step, 2 a
 * pulser firing, the block's first, 3 a pattern note's onset): the last of each and the counts, in samples since boot;
 * each step, firing or onset's distance from the master's last tick (its least and its most since clk_mark); a log of
 * them all (clk_log dump). A pattern onset is set against the tick of its own block (worked out after it: hx_ptn_pend) */
#define HX_LOG_N 65536u
static uint32_t hx_log[HX_LOG_N], hx_log_n, hx_last[4], hx_cnt[4], hx_cnt0[4];
static int32_t hx_omin[4] = {0, 0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF}, hx_omax[4] = {0, -0x7FFFFFFF, -0x7FFFFFFF,
                                                                                    -0x7FFFFFFF};
static uint8_t hx_ptn_pend;
static volatile int8_t host_clk_legacy = -1;  /* clk_legacy: waiting for the main loop's input pass */
static void hx_ev(uint32_t k, uint32_t at)   /* (kind 0: its distances are the ticks' intervals, a restart's short one) */
{
    uint32_t t = blk_t + at;
    int32_t o = (int32_t)(t - hx_last[0]);
    hx_last[k] = t;
    hx_cnt[k]++;
    if (hx_log_n < HX_LOG_N)
        hx_log[hx_log_n] = k << 30 | (t & 0x3FFFFFFFu);
    hx_log_n++;
    hx_omin[k] = o < hx_omin[k] ? o : hx_omin[k];
    hx_omax[k] = o > hx_omax[k] ? o : hx_omax[k];
}
static void hx_mark_clk(void)
{
    uint32_t k;
    for (k = 0; k < 4u; k++) {
        hx_cnt0[k] = hx_cnt[k];
        hx_omin[k] = 0x7FFFFFFF;
        hx_omax[k] = -0x7FFFFFFF;
    }
}
#define HX_EV(k, at) hx_ev((k), (uint32_t)(at))
#else
#define HX_EV(k, at) ((void)0)
#endif
static float glide_s(void) { return (float)GLIDE_MS[clamp(glide_i, 0, GLIDE_N - 1)] * 0.001f; }
static void glide_to(int32_t note, int legato)   /* audio: the pitch's target changes (or not) */
{
    if (note == glide_note)
        return;
    glide_note = note;
    easel_glide_set(&glide, (float)note, porta_i == PORTA_ON || (porta_i == PORTA_LEGATO && legato));
}

/* THE PATTERN SEQUENCER (core/easel_pattern): one pattern of up to 64 steps and 64 notes, played in a loop, recorded
 * LIVE (the notes as played: their times, lengths, velocities and the silences between, to 1/512 of a step: no
 * quantisation, only the loop's end on a step) or in STEP (a note a step, ALGO a silence). Its own tempo (40..240 BPM)
 * and division (1/4 .. 1/32), or the MIDI clock (ARP / CLOCK's SYNC MIDI: Start from the top, Stop holds, Continue);
 * the SEQ module's third page (PATTERN): K1 MODE, K2 LENGTH, K3 DIVISION, K4 TEMPO. REC: a take (held: clear, asked);
 * PLAY: play / stop (held: the drone, as before); during a take REC ends it, PLAY ends it and plays.
 * The engine runs in the audio interrupt, at each block's start (after the keys and MIDI, before the arpeggiator):
 * the transport (the main loop's requests, ptn_req), the position (ptn_clock), the player and the recorder. The
 * pattern's note is not in the held-note stack: the voice plays the stack's top (the keys, MIDI) when there is one,
 * else the pattern's note (voice_update), so the hands always come first and their release gives the pattern's note
 * back if it still sounds (no new strike: as the note below coming back). The arpeggiator, playing held keys, comes
 * first the same way. A pattern note that sounds is a note-on as a key's: it strikes the envelope, draws random values
 * (KEYS), triggers the pulser (EXT KEYS), advances the five-stage sequencer (ADVANCE KEYS); one that the hands cover
 * does none of it (no double strike). Nothing it plays reaches the pattern again (it is clocked by its own tempo or
 * MIDI's, never by the pulser or a note), and it sends nothing out over MIDI: no loop. A stop, a clear, a take, a MIDI
 * Stop, the MIDI clock lost (running, no tick for three ticks' time: the position still follows the clock, short of
 * its next tick, silent until the ticks come back), app_panic: its note ends at once. The clear (REC held) asks first
 * and clears only on REC again with nothing else touched or held since the question. Ownership: `pat` is written by the audio interrupt (a take's end, a clear),
 * by the main loop only before the engine starts (the store) and for LENGTH (one byte); the take (ptn_take) by the
 * recorder during a LIVE take, by the main loop during a STEP take. The store is written only at SAVE with the
 * transport stopped: nothing written to the flash while a pattern plays or records. */
enum { PS_STOP, PS_PLAY, PS_ARM, PS_REC };   /* the transport (audio writes it): ARM a LIVE take before its first note */
enum { PQ_NONE, PQ_PLAY, PQ_STOP, PQ_REC, PQ_REC_END, PQ_REC_END_PLAY, PQ_STEP, PQ_STEP_END, PQ_STEP_END_PLAY,
       PQ_CLEAR };                   /* main loop -> audio */
enum { PF_NONE, PF_TAKE, PF_EMPTY, PF_FULL };   /* audio -> main loop: how a take ended */
enum { PAT_LIVE, PAT_STEPM, PAT_MODES };
static const char *const PAT_MODE_NAME[PAT_MODES] = {"LIVE", "STEP"};
#define PAT_BPM_MIN 40
#define PAT_BPM_MAX 240
#define PAT_STEPS_DEFAULT 16u
static easel_pattern_t pat, ptn_take;
static easel_pattern_t pat_next;                 /* (task 08) a bank's pattern on its way in (pn_request): the audio takes
                                                  * it whole, with its MODE, DIVISION and TEMPO, at the loop's end while
                                                  * the pattern plays, at once when stopped (ptn_swap_in) */
static easel_pat_cfg_t pat_next_cfg;
static volatile uint8_t ptn_swap;                /* 1: pat_next waits (set by the main loop under the lock, with pat_next
                                                  * whole; cleared by the audio as it takes it, or by the main loop) */
static easel_pat_rec_t ptn_rec;
static easel_pat_player_t ptn_pl;
static volatile uint8_t ptn_state = PS_STOP, ptn_req, ptn_flag, ptn_panic;
static volatile int32_t ptn_mode_i = PAT_LIVE;   /* K1 */
static volatile int32_t ptn_div_i = 3;           /* K3: CLK_DIV index: 1/16 */
static volatile int32_t ptn_bpm = 120;           /* K4 */
static volatile int16_t ptn_note = -1;           /* the pattern's note sounding (-1 none): audio writes */
static uint8_t ptn_vel;
static volatile uint32_t ptn_pos;                /* where the player (or a take) is, for the screen */
static volatile uint32_t ptn_arev;               /* the audio's changes to the pattern (a take, a clear) */
static uint32_t ptn_rec_at;                      /* a take's running time (position units) */
static uint32_t ptn_rem;                         /* the internal clock's remainder (exact: no drift) */
static uint32_t ptn_msince;                      /* MIDI: samples since the clock's last tick */
static volatile uint8_t ptn_mlost;               /* MIDI: running, but no tick for too long (the note ended) */
static uint32_t ptn_mf;                          /* MIDI: the units of the clock's current tick already gone */
static volatile uint32_t ptn_mticks;             /* MIDI clock ticks since the last block (midi_in) */
static volatile uint8_t ptn_mstart;              /* a MIDI Start came */
static volatile uint8_t ptn_cued;                /* the player waits for the clock's next tick (MIDI) */
static uint32_t man_ons, ptn_rec_ons;            /* the hands' note-ons (keys, MIDI); the recorder's last look */
static int16_t ptn_rec_top = -1;
static uint8_t ptn_strike;                       /* a pattern note struck in this block */
static volatile uint32_t ptn_strikes;            /* and how many, ever (the tests: one strike a note) */
static uint8_t ptn_pend;                         /* main loop: a request waiting for ptn_req to be free */
enum { PC_NONE, PC_HELD, PC_ASK, PC_SURE };   /* the clear's question: REC still held; asked; REC pressed again (the
                                               * clear done at the end of that pass, if REC alone did anything) */
static uint8_t ptn_clr;
static uint8_t ptn_defer;                     /* REC / PLAY pressed while a request still waited: done next pass */
static uint8_t ptn_stepping;                     /* main loop: a STEP take (its own: the audio is stopped) */
static uint32_t ptn_cur;                         /* the STEP take's cursor: the step the next key fills */
static int ptn_taking(void) { return ptn_stepping || ptn_state == PS_ARM || ptn_state == PS_REC; }
static int ptn_busy(void)                        /* the transport not stopped (or about to change): no flash */
{
    return ptn_state != PS_STOP || ptn_stepping || ptn_req != PQ_NONE || ptn_pend != PQ_NONE || ptn_swap;
}

static void voice_update(void)           /* audio interrupt: the stack's top is the note that sounds, else the
                                          * pattern's (the hands first) */
{
    uint8_t n, v;
    if (easel_notes_top(&notes, &n, &v)) {
        voice_vel = (float)v / 127.0f;
        voice_note = n;
        last_note = n;
    } else if (ptn_note >= 0) {
        voice_vel = (float)ptn_vel / 127.0f;
        voice_note = ptn_note;
        last_note = ptn_note;
    } else {
        voice_note = -1;
    }
}
static void note_on(uint8_t src, int32_t note, uint32_t vel)     /* audio interrupt only */
{
    easel_notes_on(&notes, src, (uint8_t)(note & 0x7F), (uint8_t)(vel < 1u ? 1u : vel > 127u ? 127u : vel));
    voice_update();
    env_trig = 1;                        /* every note-on strikes the envelope again (legato too) */
    man_ons++;                           /* (a take records a new press of the same note too) */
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
        else if (st == 0xF8u) {              /* the clock: always followed (its tempo); it fires only for the engines on
                                              * the master clock with the source MIDI */
            if (easel_clock_tick(&clk, blk_t))
                clk_fire = 1;
            mc_mt++;
            if (clk.running) {               /* (the pattern's clock on MIDI: ptn_clock) */
                ptn_mticks++;
                if (pul_ph == 0u)            /* the pulser's own division (a counter as the clock's own) */
                    pul_fire = 1;
                if (++pul_ph >= pul_div24())
                    pul_ph = 0;
                if (sync_i == SYNC_MIDI) {   /* the master's count and its beat */
                    HX_EV(0, 0);
                    mc_ticks++;
                    if (mc_ph == 0u)
                        mc_beats++;
                    if (++mc_ph >= 24u)
                        mc_ph = 0;
                }
            }
        } else if (st == 0xFAu) {            /* Start: from the top; the engines on the clock from theirs too */
            easel_clock_start(&clk);
            ptn_mstart = 1;                  /* (and the pattern: ptn_block; its ticks count from here) */
            ptn_mticks = 0;
            pul_ph = 0;
            if (sync_i == SYNC_MIDI) {
                mc_ph = 0;
                if (pul_sync == ES_CLOCK)    /* (the five-stage sequencer goes with the pulser that advances it) */
                    seq_reset_req = 1;
                if (arp_sync == ES_CLOCK)
                    easel_arp_reset(&arp);
            }
        } else if (st == 0xFBu) {
            easel_clock_continue(&clk);
        } else if (st == 0xFCu) {
            easel_clock_stop(&clk);
        }
    }
}

/* the pattern's clock: its position's advance over the last block (n samples). Internal: TEMPO and DIVISION, exact (a
 * rational step, its remainder carried: no drift). MIDI: each tick the clock sent completes the tick before (a step is
 * a whole number of ticks' units: core/easel_pattern.h), and between ticks it goes on at the measured tempo but never
 * past the next tick: locked to the clock, never ahead of it; 0 while the clock is stopped */
static uint32_t ptn_div24(void) { return CLK_DIV[clamp(ptn_div_i, 0, CLK_DIV_N - 1)]; }
static int ptn_midi(void) { return ptn_sync == ES_CLOCK && sync_i == SYNC_MIDI; }   /* the pattern on the MIDI clock */
static int ptn_mint(void) { return ptn_sync == ES_CLOCK && sync_i != SYNC_MIDI; }   /* on the internal master */
static uint32_t udiv64_32(uint64_t n, uint32_t d, uint32_t *rem)   /* n / d (fits 32 bits), shift and subtract: no
                                                                     * 64-bit division in the library (none on the FM-1's
                                                                     * toolchain for the signed one), 64 steps */
{
    uint64_t r = 0;
    uint32_t q = 0, i;
    for (i = 64; i; i--) {
        r = r << 1 | (n >> (i - 1u) & 1u);
        q <<= 1;
        if (r >= d) {
            r -= d;
            q |= 1u;
        }
    }
    *rem = (uint32_t)r;
    return q;
}
/* internal: the advance in n samples is bpm x 24 x POS_STEP x n / (60 x 44100 x ticks a step) exactly, the remainder
 * carried. For a whole block (the usual case) its quotient and remainder are worked out once for a TEMPO and DIVISION
 * (udiv64_32), then each block costs two 32-bit additions; another n (the first block) the long way */
typedef struct { uint32_t bpm, div, q, r; } ptn_cache_t;   /* a whole block's quotient and remainder, for a tempo */
/* bpm x 24 x POS_STEP x n (< 2^45: exact in 64 bits). Out of line, in a function of its own that returns the product
 * at once: the FM-1's CPU may leave a register a bit off when a 32 x 32 -> 64-bit multiply is inlined beside a load
 * (felucca-bsp docs/CPU.md, its remedy; the build's note on ptn_adv). The same integers as before, the same results */
static __attribute__((noinline)) uint64_t ptn_units(uint32_t bpm, uint32_t n)
{
    return (uint64_t)(bpm * 24u) * EASEL_PAT_POS_STEP * n;
}
static uint32_t ptn_adv(uint32_t n, uint32_t bpm, uint32_t *rem, ptn_cache_t *c)
{
    uint32_t dv = ptn_div24(), den = 60u * 44100u * dv, q, r;
    if (n != APP_BLOCK) {
        q = udiv64_32(ptn_units(bpm, n) + *rem, den, rem);
        return q;
    }
    if (bpm != c->bpm || dv != c->div) {
        c->q = udiv64_32(ptn_units(bpm, APP_BLOCK), den, &c->r);
        c->bpm = bpm;
        c->div = dv;
    }
    if (*rem >= den)                         /* (the division changed: a remainder of the old one) */
        *rem %= den;
    q = c->q;
    r = *rem + c->r;                         /* (< 2 x den < 2^27: no overflow) */
    if (r >= den) {
        r -= den;
        q++;
    }
    *rem = r;
    return q;
}
static uint32_t ptn_clock_int(uint32_t n)    /* FREE: its own TEMPO */
{
    static ptn_cache_t c;
    return ptn_adv(n, (uint32_t)clamp(ptn_bpm, PAT_BPM_MIN, PAT_BPM_MAX), &ptn_rem, &c);
}
/* CLOCK, the source INT: the master's TEMPO, the same exact rational as the master's ticks (the same rate: a step is the
 * division's ticks), so once started on the master's grid (ptn_start) it stays there, to a unit of the position */
static uint32_t ptn_rem_m;
static uint32_t ptn_clock_m(uint32_t n)
{
    static ptn_cache_t c;
    return ptn_adv(n, mc_bpm(), &ptn_rem_m, &c);
}
static uint32_t ptn_clock_midi(uint32_t n)
{
    uint32_t tu = easel_pat_tick_units(ptn_div24()), adv = 0, k = ptn_mticks, d, lim;
    ptn_mticks = 0;
    if (ptn_mf >= tu)                        /* (the division changed) */
        ptn_mf = tu - 1u;
    if (k)
        ptn_msince = 0;
    else if (ptn_msince < 0x40000000u)
        ptn_msince += n;
    lim = clk.per > 0.0f ? (uint32_t)(3.0f * clk.per) : 44100u;   /* lost: three ticks missing (50 ms .. 1 s) */
    lim = lim < 2205u ? 2205u : lim > 44100u ? 44100u : lim;
    ptn_mlost = clk.running && ptn_msince > lim;
    for (; k; k--) {                         /* each tick: the rest of the one before */
        adv += tu - ptn_mf;
        ptn_mf = 0;
    }
    if (clk.running && clk.per > 0.0f) {     /* then on at the tempo, short of the next tick */
        d = (uint32_t)((float)n / clk.per * (float)tu);
        if (ptn_mf + d >= tu)
            d = tu - 1u - ptn_mf;
        adv += d;
        ptn_mf += d;
    }
    return adv;
}

static void ptn_commit(void)                 /* audio: the take becomes the pattern */
{
    uint32_t i;
    for (i = 0; i < ptn_take.n; i++)
        pat.ev[i] = ptn_take.ev[i];
    pat.n = ptn_take.n;
    pat.steps = ptn_take.steps;
    ptn_arev++;
}

static void ptn_swap_in(void)                /* audio: the waiting pattern becomes the pattern (field by field) */
{
    uint32_t i;
    for (i = 0; i < pat_next.n; i++) {
        pat.ev[i].t = pat_next.ev[i].t;
        pat.ev[i].len = pat_next.ev[i].len;
        pat.ev[i].note = pat_next.ev[i].note;
        pat.ev[i].vel = pat_next.ev[i].vel;
    }
    pat.n = pat_next.n;
    pat.steps = pat_next.steps;
    ptn_mode_i = pat_next_cfg.mode;
    ptn_div_i = pat_next_cfg.div;
    ptn_bpm = pat_next_cfg.tempo;
    ptn_arev++;
    ptn_swap = 0;
}

/* audio, playing, a pattern waiting: the run of adv units, the swap exactly at the loop's end if it falls in it. The
 * old pattern to the loop's last unit (every note of its loop begun by then: a note begins on a sub-tick, never there),
 * then the new one from its start for the rest (its notes at 0 at once): adv units in all, the one between the two the
 * loop's end itself. The old note ends there (a loop's end ends every note). Its loop count goes on */
static void ptn_run_swap(uint32_t adv, easel_pat_out_t *o)
{
    uint32_t L = easel_pat_loop(&pat), r = ptn_pl.pos < L ? L - ptn_pl.pos : 0u, loops = ptn_pl.loops;
    int on = 0;
    if (adv < r) {
        easel_pat_play_run(&ptn_pl, &pat, adv, o);
        return;
    }
    if (r > 1u) {
        easel_pat_play_run(&ptn_pl, &pat, r - 1u, o);
        on = o->on;
    }
    ptn_swap_in();
    easel_pat_play_start(&ptn_pl, 0);
    ptn_pl.loops = loops + 1u;
    easel_pat_play_run(&ptn_pl, &pat, adv - r, o);
    o->on = (uint8_t)(o->on | on);
}

static void ptn_play_from(uint32_t pos, int16_t *note, uint8_t *vel, int *on)   /* audio: the player starts at pos */
{
    easel_pat_out_t o;
    easel_pat_play_start(&ptn_pl, pos);
    easel_pat_play_run(&ptn_pl, &pat, 0u, &o);   /* the notes at pos itself, at once */
    *note = o.note;
    *vel = o.vel;
    *on = o.on;
}

/* audio: PLAY from the loop's start: at once (internal), or at the MIDI clock's next tick (or its first after a Start
 * or Continue): nothing sounds before the clock says so */
static int mc_followed(void)                 /* another engine plays on the master now (PLAY must not move its time) */
{
    return (arp_sync == ES_CLOCK && arp_i != EASEL_ARP_OFF) || (pul_sync == ES_CLOCK && pulse_mode_i != EASEL_PULSER_OFF);
}
static uint32_t mc_until_grid(uint32_t tu)   /* INT: position units from this block's start to the master's next tick
                                              * on the pattern's grid (its DIVISION's) */
{
    uint32_t a = mc_acc < MC_NUM ? mc_acc : MC_NUM, r, j = 0, ph = mc_ph, dv = ptn_div24();
    uint32_t u = udiv64_32((uint64_t)(MC_NUM - a) * tu, MC_NUM, &r);   /* to the next tick (r: under a unit) */
    while (!on_grid(ph, dv)) {
        j++;
        if (++ph >= 24u)
            ph = 0;
    }
    return u + j * tu;
}
static void ptn_start(int midi, uint32_t tu, int16_t *note, uint8_t *vel, int *on)
{
    if (midi) {
        easel_pat_play_cue(&ptn_pl, &pat, clk.running && !ptn_mlost ? tu - (ptn_mf < tu ? ptn_mf : 0u) : tu);
        *note = -1;
    } else if (ptn_mint()) {                 /* the internal master: alone on it, it starts again with the pattern (as
                                              * FREE: at once); else the pattern waits for its grid (never moving the
                                              * others' time) */
        uint32_t before = 0;
        ptn_rem_m = 0;
        if (!mc_followed())
            mc_restart = 1;
        else
            before = mc_until_grid(tu);
        if (before) {
            easel_pat_play_cue(&ptn_pl, &pat, before);
            *note = -1;
        } else
            ptn_play_from(0, note, vel, on);
    } else
        ptn_play_from(0, note, vel, on);
}

/* audio interrupt, each block's start (after the keys and MIDI): the time since the last block, the take, the requests,
 * then the pattern's note into the voice. n_prev: the last block's samples (0 at the first) */
static void ptn_block(uint32_t n_prev)
{
    easel_pat_out_t o;
    int midi = ptn_midi(), mint = ptn_mint(), on = 0, took = 0, restart = midi && ptn_mstart;
    uint32_t a_int, a_midi, a_m, tu = easel_pat_tick_units(ptn_div24());
    uint8_t st = ptn_state, q = ptn_req, vel = ptn_vel;
    int16_t note = ptn_note;
    ptn_strike = 0;
    if (restart)                             /* MIDI Start: the ticks from it (midi_in counts them from 0) */
        ptn_mf = 0;
    ptn_mstart = 0;
    a_int = ptn_clock_int(n_prev);           /* (all three run: each keeps its state) */
    a_midi = ptn_clock_midi(n_prev);
    a_m = ptn_clock_m(n_prev);
    if (!mint)                               /* (FREE or MIDI: the master's advance not used) */
        a_m = a_int;
    if (ptn_panic) {                         /* app_panic: everything stops, the take dropped, a request too */
        ptn_panic = 0;
        ptn_req = PQ_NONE;
        q = PQ_NONE;
        st = PS_STOP;
        note = -1;
    }
    if (ptn_swap && st == PS_STOP)           /* a bank's pattern, stopped: at once (playing: at the loop's end, below) */
        ptn_swap_in();
    /* the time that passed */
    if (st == PS_PLAY) {
        if (restart) {                       /* MIDI Start: from the top, at the first tick (the clock's beat 1) */
            easel_pat_play_cue(&ptn_pl, &pat, tu);
            note = -1;
        }
        if (midi && !clk.running) {          /* stopped: the position held, the note ended */
            easel_pat_play_silence(&ptn_pl);
            note = -1;
        } else if (midi && ptn_mlost) {      /* the clock lost (no Stop, no tick for three ticks' time): the position
                                              * still follows the clock's own (never past its next tick: in phase when
                                              * the ticks come back), silent: the note ended, none hangs */
            easel_pat_play_run(&ptn_pl, &pat, a_midi, &o);
            easel_pat_play_silence(&ptn_pl);
            note = -1;
        } else {
            if (ptn_swap)                    /* (a bank's pattern waits: in at the loop's end) */
                ptn_run_swap(midi ? a_midi : a_m, &o);
            else
                easel_pat_play_run(&ptn_pl, &pat, midi ? a_midi : a_m, &o);
            note = o.note;
            vel = o.vel;
            on = o.on;
        }
        ptn_pos = ptn_pl.pos;
    } else if (st == PS_ARM || st == PS_REC) {   /* a take keeps the pattern's clock (MIDI's when it runs) */
        ptn_rec_at += midi && clk.running && !ptn_mlost ? a_midi : a_m;
        ptn_pos = easel_pat_rec_elapsed(&ptn_rec, ptn_rec_at);
        if (st == PS_REC && easel_pat_rec_full(&ptn_rec, ptn_rec_at)) {   /* 64 steps: the take ends, stopped */
            took = 1;
            q = PQ_REC_END;
        }
    }
    /* a LIVE take: the hands' note (the stack's top: keys and MIDI, not the arpeggio) at this block's start */
    if ((st == PS_ARM || st == PS_REC) && !took) {
        uint8_t tn, tv;
        int16_t top = easel_notes_top(&notes, &tn, &tv) ? (int16_t)tn : -1;
        if (top != ptn_rec_top || (top >= 0 && man_ons != ptn_rec_ons)) {
            if (top >= 0 || st == PS_REC) {
                if (easel_pat_rec_note(&ptn_rec, ptn_rec_at, top, tv)) {   /* 64 notes: the take ends */
                    took = 1;
                    q = PQ_REC_END;
                } else if (top >= 0)
                    st = PS_REC;
            }
            ptn_rec_top = top;
            ptn_rec_ons = man_ons;
        }
    }
    /* the main loop's request (one at a time); a take that ended full here leaves it for the next block */
    if (q != PQ_NONE) {
        if (!took)
            ptn_req = PQ_NONE;
        switch (q) {
        case PQ_PLAY:
            if (pat.n) {
                ptn_start(midi, tu, &note, &vel, &on);
                st = PS_PLAY;
            }
            break;
        case PQ_STOP:
            st = PS_STOP;
            note = -1;
            break;
        case PQ_REC: {                       /* a LIVE take: from its first note; the pattern stops */
            uint8_t tn, tv;
            easel_pat_rec_begin(&ptn_rec, &ptn_take);
            ptn_rec_at = 0;
            ptn_rec_top = easel_notes_top(&notes, &tn, &tv) ? (int16_t)tn : -1;   /* (a key held: not a new note) */
            ptn_rec_ons = man_ons;
            ptn_pos = 0;
            st = PS_ARM;
            note = -1;
            break;
        }
        case PQ_REC_END:
        case PQ_REC_END_PLAY:
            if (st == PS_ARM || st == PS_REC) {
                uint32_t rel = easel_pat_rec_elapsed(&ptn_rec, ptn_rec_at);
                int got = easel_pat_rec_end(&ptn_rec, ptn_rec_at);
                if (got && ptn_take.n) {
                    ptn_commit();
                    ptn_flag = took ? PF_FULL : PF_TAKE;
                } else
                    ptn_flag = PF_EMPTY;     /* no note: the pattern as it was */
                st = PS_STOP;
                note = -1;
                if (q == PQ_REC_END_PLAY && pat.n) {   /* on at once: early, the loop's end comes (the take's time
                                                         * goes on); late, from the start (its first note now) */
                    uint32_t L = easel_pat_loop(&pat);
                    if (got && ptn_take.n && rel < L)
                        ptn_play_from(rel, &note, &vel, &on);
                    else
                        ptn_start(midi, tu, &note, &vel, &on);
                    st = PS_PLAY;
                }
            } else if (q == PQ_REC_END_PLAY && st == PS_STOP && pat.n) {   /* (the take ended full just before: PLAY
                                                                           * still plays) */
                ptn_start(midi, tu, &note, &vel, &on);
                st = PS_PLAY;
            }
            break;
        case PQ_STEP:                        /* a STEP take: the main loop builds it; the pattern stops */
            st = PS_STOP;
            note = -1;
            break;
        case PQ_STEP_END:
        case PQ_STEP_END_PLAY:
            if (ptn_take.steps >= 1u && ptn_take.n) {
                ptn_commit();
                ptn_flag = ptn_take.steps >= EASEL_PAT_STEPS ? PF_FULL : PF_TAKE;
            } else
                ptn_flag = PF_EMPTY;
            st = PS_STOP;
            note = -1;
            if (q == PQ_STEP_END_PLAY && pat.n) {
                ptn_start(midi, tu, &note, &vel, &on);
                st = PS_PLAY;
            }
            break;
        case PQ_CLEAR:
            easel_pat_clear(&pat, PAT_STEPS_DEFAULT);
            ptn_arev++;
            st = PS_STOP;
            note = -1;
            break;
        default:
            break;
        }
    }
    ptn_state = st;
    ptn_cued = st == PS_PLAY && easel_pat_play_cued(&ptn_pl);
    if (st == PS_PLAY)
        ptn_pos = ptn_pl.pos;
    /* the pattern's note into the voice: under the hands' (the stack's top) it waits, silent, and strikes nothing */
#ifdef PLAT_HOST
    if (on && note >= 0)
        hx_ptn_pend = 1;                     /* (the tests: a pattern note's onset, at the block's start: mclk_block) */
#endif
    if (note != ptn_note || on) {
        ptn_note = note;
        ptn_vel = vel;
        if (!notes.n) {
            voice_update();
            if (on && note >= 0) {           /* a note-on, as a key's (see above) */
                env_trig = 1;
                ptn_strike = 1;
                ptn_strikes++;
            }
        }
    }
}

/* audio interrupt, each block (after the pattern, which may ask it to start again): the master clock's tick in this
 * block (INT: mc_at, its place mc_tph), or MIDI's loss (MIDI: its ticks came in midi_in) */
static void mclk_block(uint32_t n)
{
    int midi = sync_i == SYNC_MIDI;
    mc_at = -1;
    if (midi) {
        uint32_t lim;
        mc_was_midi = 1;
        mc_restart = 0;                       /* (MIDI's own Start does that) */
        if (mc_mt)
            mc_since = 0;
        else if (mc_since < 0x40000000u)
            mc_since += n;
        lim = clk.per > 0.0f ? (uint32_t)(3.0f * clk.per) : 44100u;   /* three ticks missing (50 ms .. 1 s) */
        lim = lim < 2205u ? 2205u : lim > 44100u ? 44100u : lim;
        clk_lost = clk.running && mc_since > lim;
#ifdef PLAT_HOST
        if (hx_ptn_pend) {
            hx_ptn_pend = 0;
            HX_EV(3, 0);
        }
#endif
        return;
    }
    clk_lost = 0;
    if (mc_was_midi || mc_restart) {         /* INT again, or PLAY alone on it: a tick now, a quarter's first */
        mc_was_midi = 0;
        mc_restart = 0;
        mc_acc = MC_NUM;
        mc_ph = 0;
    }
    {
        uint32_t den = mc_bpm() * 24u, need;
        if (mc_acc > MC_NUM)                  /* (a faster tempo: due now) */
            mc_acc = MC_NUM;
        need = (MC_NUM - mc_acc + den - 1u) / den;
        if (need < n) {
            mc_at = (int16_t)need;
            mc_tph = mc_ph;
            if (mc_ph == 0u)
                mc_beats++;
            mc_ph = mc_ph + 1u >= 24u ? 0u : (uint8_t)(mc_ph + 1u);
            mc_ticks++;
            mc_acc = mc_acc + need * den - MC_NUM + (n - need) * den;
            HX_EV(0, need);
        } else
            mc_acc += n * den;
    }
#ifdef PLAT_HOST
    if (hx_ptn_pend) {
        hx_ptn_pend = 0;
        HX_EV(3, 0);
    }
#endif
}

/* ------------------------------------------------------------------ scope --- */
/* The OSC screen's picture of the oscillator: the complex oscillator's own output (osc_buf: after fold and AM, before
 * the LPGs and MASTER), taken by the audio interrupt in a bounded capture and drawn by the main loop. One buffer and a
 * hand-off, no lock: the main loop asks (SC_REQ) with the samples it wants per point, the interrupt starts at its next
 * block (noting the main oscillator's phase there, for the trigger), keeps the min and the max of each group of sc_dec
 * samples (a peak-detect capture: a decimated picture shows no alias) until SCOPE_N points are in, then says SC_READY
 * and leaves the buffer alone until the main loop, done drawing, sets SC_IDLE. The interrupt's share is a copy of at
 * most APP_BLOCK samples a block, only while a capture runs (on the OSC screen); it draws nothing. */
#define SCOPE_N 512u                          /* points per capture: 2 KB of min / max */
enum { SC_IDLE, SC_REQ, SC_RUN, SC_READY };
static volatile uint8_t sc_state;
static volatile uint32_t sc_dec_req = 1u;     /* main loop -> interrupt (written only in SC_IDLE): samples per point */
static int16_t sc_min[SCOPE_N], sc_max[SCOPE_N];
static uint32_t sc_ph0, sc_inc0, sc_dec;      /* the capture's start: the main phase (Q32) and increment, the grouping */
static uint32_t sc_n, sc_k;                   /* interrupt only: points filled, samples in the point being filled */
static volatile uint32_t sc_caps;             /* captures completed */
#define SC_FENCE() __asm__ volatile("" ::: "memory")   /* a compiler barrier (as unity.c's RING_PUBLISH): the buffer's
                                                         * accesses stay on their side of the state; one core */

static void scope_start(void)                 /* audio interrupt, before the block's oscillator is rendered */
{
    if (sc_state != SC_REQ)
        return;
    sc_ph0 = easel_cx_main_phase(&osc, &sc_inc0);
    sc_dec = sc_dec_req;
    sc_n = sc_k = 0;
    sc_state = SC_RUN;
}

static void scope_take(const float *x, uint32_t n)   /* audio interrupt: the block's oscillator output */
{
    uint32_t i;
    if (sc_state != SC_RUN)
        return;
    for (i = 0; i < n && sc_n < SCOPE_N; i++) {
        float f = x[i] * 32767.0f;
        int16_t v = (int16_t)(f > 32767.0f ? 32767 : f < -32767.0f ? -32767 : (int32_t)f);
        if (!sc_k || v < sc_min[sc_n])
            sc_min[sc_n] = v;
        if (!sc_k || v > sc_max[sc_n])
            sc_max[sc_n] = v;
        if (++sc_k >= sc_dec) {
            sc_k = 0;
            sc_n++;
        }
    }
    if (sc_n >= SCOPE_N) {
        sc_caps++;
        SC_FENCE();
        sc_state = SC_READY;
    }
}

/* VOLTAGE ART's view of the oscillators: the same hand-off as the scope's (VA_REQ from the main loop, VA_RUN, VA_READY,
 * the buffer the main loop's until it says VA_IDLE), a second one so the OSC screen's is left alone: VA_N points of the
 * complex oscillator (osc_buf) and of the modulator's own signal (mod_buf, before LPG 2) side by side, one sample every
 * va_dec (the same instants for both: XY needs pairs), and the main oscillator's phase at the start (the trigger). With
 * it, always (four bytes a draw: VOLTAGE ART's UNCERTAINTY starts from the draws before it came), the Source of
 * Uncertainty's draws as they happen: each new value set (its four values, 0..255) into a ring of VA_NODES, inside a
 * sequence count (va_take_nodes: a whole copy or none). Copies only; nothing drawn here; no capture while VOLTAGE
 * ART is not up */
#define VA_N 512u
#define VA_NODES 16u
enum { VA_IDLE, VA_REQ, VA_RUN, VA_READY };
static volatile uint8_t va_state;
static volatile uint32_t va_dec_req = 1u;     /* main loop -> interrupt (written only in VA_IDLE): samples per point */
static int16_t va_a[VA_N], va_b[VA_N];        /* main, modulator */
static uint32_t va_ph0, va_inc0, va_dec;      /* the capture's start: the main phase (Q32), its increment; the grouping */
static uint32_t va_n, va_k;                   /* interrupt only */
static volatile uint32_t va_caps;
static uint8_t va_node[VA_NODES][4];          /* the draws: ring, va_node_n written so far */
static volatile uint32_t va_node_n, va_nseq;
static uint32_t va_rlast;                     /* interrupt only: rnd.count at the last look */

static void va_start(void)                    /* audio interrupt, before the block's oscillator is rendered */
{
    if (va_state != VA_REQ)
        return;
    va_ph0 = easel_cx_main_phase(&osc, &va_inc0);
    va_dec = va_dec_req;
    va_n = va_k = 0;
    va_state = VA_RUN;
}

static int16_t va_q15(float f)
{
    f *= 32767.0f;
    return (int16_t)(f > 32767.0f ? 32767 : f < -32767.0f ? -32767 : (int32_t)f);
}

static void va_take(const float *x, const float *m, uint32_t n)   /* audio interrupt: the block's two signals */
{
    uint32_t i;
    if (va_state == VA_RUN) {
        for (i = 0; i < n && va_n < VA_N; i++) {
            if (!va_k) {
                va_a[va_n] = va_q15(x[i]);
                va_b[va_n] = va_q15(m[i]);
                va_n++;
            }
            if (++va_k >= va_dec)
                va_k = 0;
        }
        if (va_n >= VA_N) {
            va_caps++;
            SC_FENCE();
            va_state = VA_READY;
        }
    }
    if (rnd.count != va_rlast) {              /* a draw (or several) this block: the values now, as a node */
        uint8_t *d = va_node[va_node_n % VA_NODES];
        va_nseq++;
        SC_FENCE();
        for (i = 0; i < 4u; i++)
            d[i] = (uint8_t)(fm_clampf(rnd.v[i], 0.0f, 1.0f) * 255.0f + 0.5f);
        va_node_n++;
        SC_FENCE();
        va_nseq++;
        va_rlast = rnd.count;
    }
}

/* --------------------------------------------------------- the panels' view of the engine --- */
/* The ENVELOPE GENERATOR, DUAL LOW PASS GATE, PULSER and SOURCE OF UNCERTAINTY screens see the engine only through
 * this snapshot, which the audio interrupt publishes at the end of each block while one of them is shown (vis_on): the
 * envelope's stage, level and sustain progress, the two vactrol cells, each channel's output (after its LPG, before the
 * mixer) as a peak meter with a release, the pulser's ramp, mode, state and firings, the four stored random values and
 * their smoothed copies (and the pulser's ring, below). A sequence count around the writes (odd: being written) gives the main loop a whole copy without a
 * lock: the interrupt preempts the main loop, never the other way, so a copy read between two equal even counts is
 * consistent. The engine is only read; the cost, a pass over the block's two channels, only while shown. */
typedef struct {
    float env, held, cell1, cell2, pk1, pk2;  /* level 0..1, sustain's share done 0..1, cells 0..1, peaks (full = 1) */
    uint8_t stage, gate;
    float pcv;                                /* the pulser: its ramp now 0..1, its mode as running, running or not */
    uint8_t pmode, pactive;
    uint32_t pcount, p_age;                   /* firings ever; blocks since the last (saturates) */
    float rv[EASEL_RND_N], rsm[EASEL_RND_N];  /* the Source of Uncertainty: held values and smoothed copies, 0..1 */
    uint32_t rcount, r_age;                   /* draws ever; blocks since the last */
    uint8_t sstage, sstarted;                 /* the sequencer: the stage it stands on (0..4), played or not yet */
    uint32_t ssteps, spulses, s_adv_age, s_pls_age;   /* advances, pulses ever; blocks since the last of each */
    float rdry, rwet;                         /* the spring reverb: its input and what it adds (peak meters, full = 1) */
    uint8_t ractive;                          /* the springs running (amount or its ramp above 0) */
    float mxo[EASEL_MX_DST_COUNT];            /* the matrix: each destination's sum now, -1..1 of its full scale */
    uint8_t valid;                            /* VIS_*: the parts published since the screen came (the rest is old) */
} vis_t;
/* what the screen shown needs (main loop -> interrupt): each part of the work only for its own screen, and started
 * afresh when its screen comes back (the meters from silence, the pulser's past empty, the ages unknown): nothing seen
 * on the screen happened while it was not looked at */
enum { VIS_ENV = 1u, VIS_LPG = 2u, VIS_PULSE = 4u, VIS_RND = 8u, VIS_SEQ = 16u, VIS_RVB = 32u, VIS_MX = 64u,
       VIS_HOME = 128u };                     /* HOME: the pulser's lamp and state (with VIS_LPG, VIS_RND, VIS_SEQ) */
static volatile uint8_t vis_on;               /* VIS_*: the screen shown (0: none of these) */
static uint8_t vis_was;                       /* interrupt only: vis_on at the last block */
static volatile uint32_t vis_work, ph_work;   /* blocks that did snapshot work / ring work since the screen changed */
static volatile uint32_t vis_seq;
static vis_t vis_pub;                         /* written by the interrupt inside the sequence count only */
static float vis_pk1, vis_pk2;                /* interrupt only: the meters */
static uint32_t vis_p_age = 100000u, vis_r_age = 100000u, vis_r_last;   /* interrupt only: the ages, the last count */
static uint32_t vis_s_adv = 100000u, vis_s_pls = 100000u, vis_s_steps, vis_s_pulses;   /* interrupt only: the
                                              * sequencer's ages, and its counts at the last block */
static float vis_rdry, vis_rwet;              /* interrupt only: the reverb's meters */
static uint8_t vis_rise, vis_valid;           /* interrupt only: the parts just started; published since the screen came */
/* the pulser's recent past, for its screen (VIS_PULSE): one point a group of ph_dec blocks (the ramp's highest, and
 * whether it fired), PH_N of them in a ring; the main loop picks the grouping for its time scale (ph_dec_req: a change
 * starts the ring again, ph_fill). The interrupt changes the ring (a point, ph_head, ph_fill, a new start) inside its
 * own sequence count, ph_seq: the main loop copies the points, the head and the count together (ph_take), and keeps the
 * copy only if the count did not move meanwhile */
#define PH_N 160u
static uint8_t ph_cv[PH_N], ph_fire[PH_N];
static volatile uint32_t ph_head, ph_fill, ph_dec_req = 1u, ph_seq;
static uint32_t ph_dec = 1u, ph_k;            /* interrupt only */
static float ph_max;
static uint8_t ph_f;
#define VIS_REL 0.93f                         /* a meter's release a block: -20 dB in about 0.18 s */

static void vis_publish(const float *ch1, const float *ch2, uint32_t n)   /* audio interrupt, the block's end */
{
    uint32_t i;
    uint8_t on = vis_on, rise = (uint8_t)(on & ~vis_was);   /* the screen shown; the one just come */
    if (on != vis_was) {
        vis_work = ph_work = 0;
        vis_valid = 0;
    }
    vis_was = on;
    vis_rise = rise;
    if (!on)
        return;
    vis_work++;
    if (on & VIS_LPG) {                       /* DUAL LPG: the channels' peak meters */
        float p1 = 0.0f, p2 = 0.0f;
        if (rise & VIS_LPG)
            vis_pk1 = vis_pk2 = 0.0f;
        for (i = 0; i < n; i++) {
            float a = fm_fabsf(ch1[i]), b = fm_fabsf(ch2[i]);
            p1 = a > p1 ? a : p1;
            p2 = b > p2 ? b : p2;
        }
        vis_pk1 = p1 > vis_pk1 * VIS_REL ? p1 : vis_pk1 * VIS_REL;
        vis_pk2 = p2 > vis_pk2 * VIS_REL ? p2 : vis_pk2 * VIS_REL;
    }
    if (on & VIS_PULSE) {                     /* PULSER: the block's ramp and firings into the ring, its lamp */
        float m = 0.0f;
        for (i = 0; i < n; i++)
            m = pulse_cv[i] > m ? pulse_cv[i] : m;
        ph_work++;
        ph_seq++;
        SC_FENCE();
        if (ph_dec != ph_dec_req || (rise & VIS_PULSE)) {   /* a new time scale, or the screen back: start again */
            ph_dec = ph_dec_req;
            ph_k = 0;
            ph_max = 0.0f;
            ph_f = 0;
            ph_fill = 0;
        }
        ph_max = m > ph_max ? m : ph_max;
        ph_f |= pev.n > 0u;
        if (++ph_k >= ph_dec) {
            uint32_t h = ph_head % PH_N;
            ph_cv[h] = (uint8_t)(fm_clampf(ph_max, 0.0f, 1.0f) * 255.0f + 0.5f);
            ph_fire[h] = ph_f;
            ph_head++;
            if (ph_fill < PH_N)
                ph_fill++;
            ph_k = 0;
            ph_max = 0.0f;
            ph_f = 0;
        }
        SC_FENCE();
        ph_seq++;
        if (rise & VIS_PULSE)
            vis_p_age = 100000u;
        vis_p_age = pev.n ? 0u : vis_p_age < 100000u ? vis_p_age + 1u : vis_p_age;
    } else if (on & VIS_HOME) {               /* HOME: the pulser's lamp only (no ring: no picture of its past) */
        if (rise & VIS_HOME)
            vis_p_age = 100000u;
        vis_p_age = pev.n ? 0u : vis_p_age < 100000u ? vis_p_age + 1u : vis_p_age;
    }
    if (on & VIS_RND) {                    /* UNCERTAINTY: how long since a draw (the bars' red outline) */
        if (rise & VIS_RND) {
            vis_r_last = rnd.count;
            vis_r_age = 100000u;
        }
        vis_r_age = rnd.count != vis_r_last ? 0u : vis_r_age < 100000u ? vis_r_age + 1u : vis_r_age;
        vis_r_last = rnd.count;
    }
    if (on & VIS_SEQ) {                       /* SEQUENCER: how long since it advanced, since a stage's pulse */
        if (rise & VIS_SEQ) {                 /* (by its counts: the SEQ button's steps too, as the events') */
            vis_s_adv = vis_s_pls = 100000u;
            vis_s_steps = seq.steps;
            vis_s_pulses = seq.pulses;
        }
        vis_s_adv = seq.steps != vis_s_steps ? 0u : vis_s_adv < 100000u ? vis_s_adv + 1u : vis_s_adv;
        vis_s_pls = seq.pulses != vis_s_pulses ? 0u : vis_s_pls < 100000u ? vis_s_pls + 1u : vis_s_pls;
        vis_s_steps = seq.steps;
        vis_s_pulses = seq.pulses;
    }
}                                             /* (published at the block's end: vis_commit) */

/* SPRING REVERB: what the springs add, measured: the block before them (the mix, into mod_buf: free after the mixer)
 * and after them; the difference is the reverb's own output (amount x wet, through its limiter), the copy its input */
static void vis_rvb_pre(const float *x, float *copy, uint32_t n)   /* audio interrupt, before the springs */
{
    uint32_t i;
    if (!(vis_was & VIS_RVB))
        return;
    for (i = 0; i < n; i++)
        copy[i] = x[i];
}

static void vis_rvb_post(const float *x, const float *copy, uint32_t n)   /* audio interrupt, after them */
{
    uint32_t i;
    float d = 0.0f, w = 0.0f;
    if (!(vis_was & VIS_RVB))
        return;
    if (vis_rise & VIS_RVB)
        vis_rdry = vis_rwet = 0.0f;
    for (i = 0; i < n; i++) {
        float a = fm_fabsf(copy[i]), b = fm_fabsf(x[i] - copy[i]);
        d = a > d ? a : d;
        w = b > w ? b : w;
    }
    vis_rdry = d > vis_rdry * VIS_REL ? d : vis_rdry * VIS_REL;
    vis_rwet = w > vis_rwet * VIS_REL ? w : vis_rwet * VIS_REL;
}

/* the block's end: the parts the screen shown needs, inside the sequence count (vis_take: a whole copy) */
static void vis_commit(uint32_t n)
{
    uint32_t i;
    uint8_t on = vis_was;
    if (!on)
        return;
    vis_valid |= on;
    vis_seq++;
    SC_FENCE();
    vis_pub.valid = vis_valid;
    if (on & VIS_ENV) {
        vis_pub.env = env.level;
        vis_pub.held = env.sus_n ? (float)env.held / (float)env.sus_n : 1.0f;
        vis_pub.stage = env.stage;
        vis_pub.gate = env.gate;
    }
    if (on & VIS_LPG) {
        vis_pub.cell1 = vac.l;
        vis_pub.cell2 = vac2.l;
        vis_pub.pk1 = vis_pk1;
        vis_pub.pk2 = vis_pk2;
    }
    if (on & (VIS_PULSE | VIS_HOME)) {
        vis_pub.pcv = pulse_cv[n - 1u];
        vis_pub.pmode = pulser.mode;
        vis_pub.pactive = pulser.active;
        vis_pub.pcount = pulser.count;
        vis_pub.p_age = vis_p_age;
    }
    if (on & VIS_RND) {
        for (i = 0; i < EASEL_RND_N; i++) {
            vis_pub.rv[i] = rnd.v[i];
            vis_pub.rsm[i] = rnd.sm[i];
        }
        vis_pub.rcount = rnd.count;
        vis_pub.r_age = vis_r_age;
    }
    if (on & VIS_SEQ) {
        vis_pub.sstage = seq.stage;
        vis_pub.sstarted = seq.started;
        vis_pub.ssteps = seq.steps;
        vis_pub.spulses = seq.pulses;
        vis_pub.s_adv_age = vis_s_adv;
        vis_pub.s_pls_age = vis_s_pls;
    }
    if (on & VIS_RVB) {
        vis_pub.rdry = vis_rdry;
        vis_pub.rwet = vis_rwet;
        vis_pub.ractive = spring.active;
    }
    if (on & VIS_MX)                          /* MODULATION PATCH: what each destination gets now (8 floats) */
        for (i = 0; i < EASEL_MX_DST_COUNT; i++)
            vis_pub.mxo[i] = mx.out[i];
    SC_FENCE();
    vis_seq++;
}

/* main loop: the pulser's past, oldest first, into cv / fire (PH_N each), with the head and the count (*n points)
 * read with them: 1 = a whole copy; 0 = the interrupt changed the ring during the copy each of 4 times (not seen: a
 * copy of at most 2 x 160 bytes against a block of 5.8 ms), nothing to use: the screen keeps its picture until the next
 * frame. Never waits for the interrupt, never holds it off */
static int ph_take(uint8_t *cv, uint8_t *fire, uint32_t *n, uint32_t *head)
{
    uint32_t tries, s, h, f, k;
    for (tries = 0; tries < 4u; tries++) {
        s = ph_seq;
        SC_FENCE();
        h = ph_head;
        f = ph_fill;
        for (k = 0; k < f && k < PH_N; k++) {
            uint32_t j = (h - f + k) % PH_N;
            cv[k] = ph_cv[j];
            fire[k] = ph_fire[j];
        }
        SC_FENCE();
        if (!(s & 1u) && s == ph_seq) {
            *n = f < PH_N ? f : PH_N;
            *head = h;
            return 1;
        }
    }
    return 0;
}

static void vis_take(vis_t *v)                /* main loop: a whole copy */
{
    uint32_t s;
    do {
        s = vis_seq;
        SC_FENCE();
        *v = vis_pub;
        SC_FENCE();
    } while ((s & 1u) || s != vis_seq);
}

void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    uint32_t i, a, b;
    int gate, key, kstrike, mode = lpg_mode_i, mx_live, pmode, arp_first = 0, psync, pfire;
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
        arp_acc = 0;
        easel_glide_set(&glide, (float)glide_note, 0);
    }
    clk_fire = 0;
    pul_fire = 0;
    mc_mt = 0;
    if (rnd_seed_req) {                  /* a preset loaded: its seed for the next draws (the values held stay: no step) */
        easel_random_t t;
        easel_random_init(&t, rnd_seed_val);
        rnd.s = t.s;
        rnd_seed_req = 0;
    }
    kbd_drain();                         /* the keyboard's events, then MIDI's: the later source wins a tie in one block */
    midi_in();
    {                                    /* the pattern sequencer: the last block's time, then its note (ptn_block) */
        static uint32_t n_prev;
        ptn_block(n_prev);
        n_prev = n > APP_BLOCK ? APP_BLOCK : n;
    }
    mclk_block(n > APP_BLOCK ? APP_BLOCK : n);   /* the master clock: this block's tick (after PLAY: ptn_start) */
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
        if (arp_note >= 0) {             /* the arpeggio sounds, not the stack's top (velocity: the last key's) */
            voice_note = arp_note;
            last_note = arp_note;
        } else                           /* no key held: the pattern's note, or none (voice_update) */
            voice_update();
    } else if (arp_note >= 0) {          /* switched off while playing: the keys' own note again */
        arp_note = -1;
        easel_arp_reset(&arp);
        voice_update();
    }
    easel_ev_clear(&aev);                /* the arpeggiator's clock: its steps in this block (none when it is silent) */
    if (arp_note >= 0) {
        uint32_t nn = n > APP_BLOCK ? APP_BLOCK : n;
        if (arp_first) {
            arp_acc = 0;                 /* a new run: its first note now, the next a step later */
            arp_steps++;
        }
        if (arp_sync == ES_CLOCK && sync_i == SYNC_MIDI) {
            if (clk_fire && !arp_first)  /* (the clock's division, at the block's start) */
                easel_ev_add(&aev, 0u);
        } else if (arp_sync == ES_CLOCK) {   /* the internal master: its tick on the DIVISION's grid, at its sample */
            if (mc_at >= 0 && on_grid(mc_tph, CLK_DIV[clamp(div_i, 0, CLK_DIV_N - 1)]) && !(arp_first && mc_at == 0))
                easel_ev_add(&aev, (uint32_t)mc_at);
        } else {
            uint32_t num = 60u * 44100u * CLK_DIV[clamp(div_i, 0, CLK_DIV_N - 1)];
            uint32_t den = (uint32_t)clamp(arp_bpm, ARP_BPM_MIN, ARP_BPM_MAX) * 24u, pos = 0, need;
            if (arp_acc > num)           /* (a faster tempo or division: due now, once) */
                arp_acc = num;
            for (;;) {
                need = arp_acc >= num ? 0u : (num - arp_acc + den - 1u) / den;
                if (pos + need >= nn)
                    break;
                pos += need;
                if (pos || !arp_first)
                    easel_ev_add(&aev, pos);
                arp_acc = arp_acc + need * den - num;
                if (!need && !pos)       /* (due at the block's start with the first note there: that note is it) */
                    break;
            }
            arp_acc += (nn - pos) * den;
        }
    } else
        arp_acc = 0;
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
    kstrike = arp_i != EASEL_ARP_OFF ? (arp_first || ptn_strike) : key;   /* with the arpeggiator, its notes instead
                                                                            * (and the pattern's, no key held) */
    mx_sync();                               /* the matrix: the PATCH page's edits; busy: cords in use, or settling */
    mx_live = easel_mx_busy(&mx);
    period_s = (float)period_ms() * 0.001f;
    if (mx_live)                             /* the matrix's PERIOD, from its last tick (the block before) */
        period_s *= easel_exp2f(easel_mx_value(&mx, EASEL_MX_DST_PERIOD));
    pmode = pulse_mode_i;
    psync = pul_sync == ES_CLOCK && pmode != EASEL_PULSER_OFF;   /* on the master clock: TRIG at its divisions (CYCLE
                                                                * the same), the ramp one division long, PERIOD and its
                                                                * modulation not used */
    if (psync && sync_i == SYNC_MIDI) {      /* MIDI clock: it fires at the clock's divisions, its ramp spans one (the
                                              * measured tempo; the knob's period until there is one) */
        float cp = pul_div > 0 ? clk.per * (float)pul_div24() : easel_clock_period(&clk);
        if (cp > 0.0f)
            period_s = cp * (1.0f / 44100.0f);
        pmode = EASEL_PULSER_TRIG;
    } else if (psync) {                      /* the internal master: exact */
        period_s = (float)pul_div24() * 60.0f / (float)(mc_bpm() * 24u);
        pmode = EASEL_PULSER_TRIG;
    }
    easel_pulser_set(&pulser, (easel_pulser_mode_t)pmode, period_s);
    if (pulse_manual_req) {
        pulse_manual_req = 0;
        easel_pulser_trigger(&pulser);
    }
    if (key && pulse_ext == EXT_KEYS)
        easel_pulser_trigger(&pulser);
    if (psync && sync_i == SYNC_MIDI && (pul_div > 0 ? pul_fire : clk_fire))
        easel_pulser_trigger(&pulser);       /* (at the block's start: up to one block of jitter) */
    pfire = psync && sync_i != SYNC_MIDI && mc_at >= 0 && on_grid(mc_tph, pul_div24()) ? mc_at : -1;
    easel_ev_clear(&pev);
    if (pfire == 0)                          /* the internal master's firing at its sample: the run cut there */
        easel_pulser_trigger(&pulser);
    if (pfire > 0) {
        easel_events_t e2;
        uint32_t k;
        easel_pulser_run(&pulser, pulse_cv, (uint32_t)pfire, &pev);
        easel_pulser_trigger(&pulser);
        e2.n = 0u;
        e2.dropped = 0u;
        easel_pulser_run(&pulser, pulse_cv + pfire, n - (uint32_t)pfire, &e2);
        for (k = 0; k < e2.n; k++)
            easel_ev_add(&pev, (uint32_t)e2.pos[k] + (uint32_t)pfire);
    } else
        easel_pulser_run(&pulser, pulse_cv, n, &pev);
    if (pev.n)
        HX_EV(2, pev.pos[0]);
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
    if (aev.n)                               /* the arpeggiator's steps (only while it sounds) */
        easel_ev_merge(&cut_ev, &aev);
    easel_env_set(&env, env_param_s(EP_ATTACK), env_param_s(EP_SUSTAIN), env_param_s(EP_DECAY));
    easel_env_set_mode(&env, (easel_env_mode_t)env_mode_i);
    scope_start();                           /* the OSC screen asked for a picture: it starts with this block */
    va_start();                              /* (VOLTAGE ART's, the same way) */
    for (a = 0; a < n; a = b) {
        uint8_t src = (uint8_t)((a == 0 && kstrike ? EVB_KEYS : 0) | (easel_ev_at(&pev, a) ? EVB_PULSE : 0)
                                | (easel_ev_at(&sev, a) ? EVB_SEQ : 0));   /* what happens at this sample */
        int strike;
        float semis = 0.0f;
        if (arp_note >= 0 && aev.n && easel_ev_at(&aev, a)) {   /* an arpeggio step on its own clock: a note-on for
                                                                  * the envelope and the random values (as KEYS) */
            int v = easel_arp_step(&arp, (easel_arp_mode_t)arp_i);
            arp_steps++;
            HX_EV(1, a);
            if (v >= 0) {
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
        if ((src & TRIG_MASK[rnd_trig_src]) && !rnd_freeze)   /* one draw per sample, whatever the sources (FREEZE:
                                                            * none; the generator waits where it is) */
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
    scope_take(osc_buf, n);                  /* (a copy only, while a capture runs: osc_buf is not changed) */
    va_take(osc_buf, mod_buf, n);            /* (VOLTAGE ART: copies only, mod_buf before LPG 2) */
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
    vis_publish(lpg_buf, mod_buf, n);        /* (only for the screen shown: what it needs, gathered) */
    easel_mix_set(&mixer, (float)mix1_pct * 0.01f, (float)mix2_pct * 0.01f);
    easel_mix_run(&mixer, lpg_buf, mod_buf, lpg_buf, n);        /* at 100 % / 0 %: channel 1, bit for bit */
    easel_spring_set(&spring, (float)rvb_amt * 0.01f, (float)rvb_ms() * 0.001f, (float)rvb_damp * 0.01f,
                     (float)rvb_char * 0.01f);
    vis_rvb_pre(lpg_buf, mod_buf, n);        /* (SPRING REVERB shown: the mix kept, in mod_buf: done with) */
    easel_spring_process(&spring, lpg_buf, n);   /* off: returns at once, nothing touched */
    vis_rvb_post(lpg_buf, mod_buf, n);
    vis_commit(n);                           /* the screen's part of the snapshot, published */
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
    ptn_panic = 1;                           /* and stops the pattern (a take dropped, a request too) */
    ptn_pend = PQ_NONE;
    ptn_defer = 0;
    ptn_stepping = 0;
    ptn_clr = PC_NONE;
}

/* --------------------------------------------------------------- settings --- */
static void settings_defaults(void)
{
    set.magic = SET_MAGIC;
    set.octave = 0;
    set.wave = 0;
    set.ble_off = 0;
    set.va = VA_SCOPE;
}

static int settings_easel_state(void)    /* an EASEL state (OBJ_PSTATE: "EPST") in the flash */
{
    uint8_t h[4];
    return plat_store_head(OBJ_PSTATE, h, 4) == 4 && h[0] == 'E' && h[1] == 'P' && h[2] == 'S' && h[3] == 'T';
}

static void settings_load(void)          /* the saved settings, or the defaults when there are none or they are wrong */
{
    int n = plat_store_load(OBJ_SETTINGS, &set, sizeof set);
    set_last = set;                          /* (the bytes as read: SAVE compares with them) */
    set_have = n == (int)sizeof set && set.magic == SET_MAGIC;
    settings_legacy = n == (int)sizeof set && set.magic == SET_MAGIC_TPL;
    if (settings_legacy && settings_easel_state())
        set.magic = SET_MAGIC;               /* EASEL's own, from before (kept as it was; written as EAS1 at a SAVE) */
    if (n != (int)sizeof set || set.magic != SET_MAGIC || set.octave < -2 || set.octave > 2 || set.wave >= WAVES ||
        set.ble_off > 1u)
        settings_defaults();                 /* (another firmware's, damaged, or none: EASEL's defaults) */
    if (set.va >= VA_MODES)                  /* (only this byte, if it alone is wrong: the rest kept) */
        set.va = VA_SCOPE;
}

static int settings_save(void)           /* SAVE: the settings, if they differ from the flash's: 0 ok (or nothing to do) */
{
    const uint8_t *a = (const uint8_t *)&set, *b = (const uint8_t *)&set_last;
    uint32_t i, same = set_have;
    int rc;
    for (i = 0; i < sizeof set && same; i++)
        same = a[i] == b[i];
    if (same)
        return 0;
    rc = app_store_save(OBJ_SETTINGS, &set, sizeof set);
    if (rc == 0) {
        set_last = set;
        set_have = 1;
    }
    return rc;
}

/* ---------------------------------------------------------- presets, macros --- */
/* EVERY SOUND PARAMETER BY NUMBER (prm_t: the variable the knobs and the audio interrupt share, its range, and, for the
 * ones a macro may move, a short name and a unit). A number never changes meaning: a preset stores the values in this
 * order (easel_preset: version 1); a parameter added later takes a new number at the end. Not in the table but in a
 * preset: the main wave (set.wave), the stages' pulses, the matrix's table (pat_*), the macros, the random seed.
 * THE MACROS: four a preset (HOME's K1..K4, at first TIMBRE, MOTION, RANDOM, SPACE), each a position 0..100 % and up to
 * four targets with a bipolar depth (-100..+100 % of the target's range at full position). Two layers: prm_base, what
 * the knobs set (what a preset stores), and the value the engine reads, written only by prm_sync: base + the sum of
 * the macros' offsets, rounded, clamped to the range. Always from the base: an offset never adds to an offset, moving a
 * macro back gives the base back, and nothing leaves its range. A module's knob moves the variable; prm_sync sees the
 * step and moves the base by it (the same feel with or without a macro on it). */
#include "easel_preset.h"
#include "easel_mutate.h"                /* EXPERIMENT's MUTATE (core/easel_mutate) */
#include "easel_rpatch.h"                /* RANDOM PATCH (core/easel_rpatch) */
enum { PU_IDX, PU_PCT, PU_TIME, PU_PERIOD, PU_GLIDE, PU_RVB, PU_ST, PU_RATIO, PU_PM, PU_OSC };
typedef struct {
    volatile int32_t *v;
    int16_t lo, hi;                           /* (PU_OSC: OSC_PARAM's, by unit_arg) */
    const char *name;                         /* a macro's target: its short name; 0: not a macro's */
    uint8_t unit, arg;
} prm_t;
static const prm_t PRM_T[] = {
    {&mod_ratio_i, 0, MOD_RATIO_N - 1, "RATIO", PU_RATIO, 0}, {&pm_idx_q, 0, PM_IDX_MAX, "PM", PU_PM, 0},
    {&fold_pct, 0, PCT_MAX, "FOLD", PU_PCT, 0}, {&am_pct, 0, PCT_MAX, "AM", PU_PCT, 0},
    {&osc_pv[P_MOD_WAVE], 0, 0, 0, PU_OSC, P_MOD_WAVE}, {&osc_pv[P_MOD_MODE], 0, 0, 0, PU_OSC, P_MOD_MODE},
    {&osc_pv[P_MOD_NOTE], 0, 0, 0, PU_OSC, P_MOD_NOTE}, {&osc_pv[P_MOD_FINE], 0, 0, 0, PU_OSC, P_MOD_FINE},
    {&osc_pv[P_PITCH_MOD], 0, 0, "PITMOD", PU_OSC, P_PITCH_MOD}, {&osc_pv[P_TIM_MOD], 0, 0, "TIMMOD", PU_OSC, P_TIM_MOD},
    {&osc_pv[P_PW], 0, 0, "PW", PU_OSC, P_PW},
    {&env_a_i, 0, TIME_N - 1, "ATTACK", PU_TIME, 0}, {&env_s_i, 0, TIME_N, 0, PU_IDX, 0},
    {&env_d_i, 0, TIME_N - 1, "DECAY", PU_TIME, 0}, {&lpg_mode_i, 0, LPG_MODES - 1, 0, PU_IDX, 0},
    {&env_mode_i, 0, EASEL_ENV_MODES - 1, 0, PU_IDX, 0},
    {&mix1_pct, 0, PCT_MAX, "LEVEL1", PU_PCT, 0}, {&mix2_pct, 0, PCT_MAX, "LEVEL2", PU_PCT, 0},
    {&lpg2_mode_i, 0, EASEL_LPG_COUNT - 1, 0, PU_IDX, 0}, {&lpg2_src, 0, SRC_COUNT - 1, 0, PU_IDX, 0},
    {&pulse_mode_i, 0, EASEL_PULSER_COUNT - 1, 0, PU_IDX, 0}, {&pulse_per_i, 0, PERIOD_N - 1, "PERIOD", PU_PERIOD, 0},
    {&pulse_ext, 0, EXT_COUNT - 1, 0, PU_IDX, 0}, {&env_trig_src, 0, TRIG_COUNT - 1, 0, PU_IDX, 0},
    {&rnd_trig_src, 0, TRIG_COUNT - 1, 0, PU_IDX, 0}, {&rnd_pitch_st, 0, 24, "RNDPIT", PU_ST, 0},
    {&rnd_tim_pct, 0, PCT_MAX, "RNDTIM", PU_PCT, 0}, {&lpg1_src, 0, SRC_COUNT - 1, 0, PU_IDX, 0},
    {&seq_adv_i, 0, ADV_COUNT - 1, 0, PU_IDX, 0}, {&seq_len, 3, (int16_t)EASEL_SEQ_STAGES, 0, PU_IDX, 0},
    {&seq_pitch_st, 0, 24, "SEQPIT", PU_ST, 0}, {&seq_tim_pct, 0, PCT_MAX, "SEQTIM", PU_PCT, 0},
    {&seq_val[0], 0, PCT_MAX, 0, PU_PCT, 0}, {&seq_val[1], 0, PCT_MAX, 0, PU_PCT, 0},
    {&seq_val[2], 0, PCT_MAX, 0, PU_PCT, 0}, {&seq_val[3], 0, PCT_MAX, 0, PU_PCT, 0},
    {&seq_val[4], 0, PCT_MAX, 0, PU_PCT, 0},
    {&rvb_amt, 0, PCT_MAX, "REVERB", PU_PCT, 0}, {&rvb_dec_i, 0, RVB_N - 1, "RVBDEC", PU_RVB, 0},
    {&rvb_damp, 0, PCT_MAX, "DAMP", PU_PCT, 0}, {&rvb_char, 0, PCT_MAX, 0, PU_PCT, 0},
    {&porta_i, 0, PORTA_MODES - 1, 0, PU_IDX, 0}, {&glide_i, 0, GLIDE_N - 1, "GLIDE", PU_GLIDE, 0},
    {&press_bi, 0, 1, 0, PU_IDX, 0}, {&seq_cont, 0, 1, 0, PU_IDX, 0},
    {&arp_i, 0, EASEL_ARP_MODES - 1, 0, PU_IDX, 0}, {&sync_i, 0, SYNC_COUNT - 1, 0, PU_IDX, 0},
    {&div_i, 0, CLK_DIV_N - 1, 0, PU_IDX, 0},
    {&arp_bpm, ARP_BPM_MIN, ARP_BPM_MAX, 0, PU_IDX, 0},   /* 48 (v1.0): the arpeggiator's tempo */
    {&mclk_bpm, MCLK_BPM_MIN, MCLK_BPM_MAX, 0, PU_IDX, 0},   /* 49 (task 07): the master clock's TEMPO */
    {&arp_sync, 0, ES_COUNT - 1, 0, PU_IDX, 0},               /* 50: the arpeggiator's sync */
    {&ptn_sync, 0, ES_COUNT - 1, 0, PU_IDX, 0},               /* 51: the pattern sequencer's */
    {&pul_sync, 0, ES_COUNT - 1, 0, PU_IDX, 0},               /* 52: the pulser's */
    {&pul_div, 0, PUL_DIV_N - 1, 0, PU_IDX, 0},               /* 53: the pulser's division (0: the ARP's) */
    {&pr_link, 0, 64, 0, PU_IDX, 0},                          /* 54 (task 08): the preset's pattern (0 none, P1..64) */
    {&pr_follow, 0, 1, 0, PU_IDX, 0},                         /* 55: PATTERN RECALL (the instrument's) */
};
#define PRM_N ((int32_t)(sizeof PRM_T / sizeof PRM_T[0]))
typedef char prm_fits[PRM_N <= (int32_t)EASEL_PR_PARAMS ? 1 : -1];   /* (a preset holds them all) */
typedef char prm_count[PRM_N == 56 ? 1 : -1];   /* (task 07: 49 + the clock's five; task 08: the pattern's link and
                                                 * PATTERN RECALL; a new one: its migration first) */
enum { PRM_FOLD = 2, PRM_PERIOD = 21, PRM_RNDTIM = 26, PRM_REVERB = 37 };   /* the four macros' first targets */
/* THE INSTRUMENT'S CLOCK SET-UP (v1.0; task 07): ARP's MODE, DIVISION and TEMPO (45, 47, 48), the master clock's SOURCE
 * (46: SYNC before task 07, the same values, INT 0 / MIDI 1) and TEMPO (49), each engine's sync (50 ARP, 51 PATTERN, 52
 * PULSER: FREE 0 / CLOCK 1) and the pulser's division on the clock (53: 0 the ARP's DIVISION, 1..6 1/4..1/32) belong to
 * the instrument, not to a sound: browsing presets (INIT, factory, user), REVERT, RECALL and MUTATE leave them as they
 * are (MUTATE keeps them: EX_MUT), no macro can take them (no name), and EDITED does not see them. A preset's record holds
 * them (the format as it was: what SAVE writes, ignored when loaded); the state at the last SAVE brings them back at
 * power-on. A state of 49 parameters (before task 07) with SYNC MIDI had its three engines on the MIDI clock and the
 * pulser on the ARP's DIVISION: it comes back so (pr_clock_migrate) */
/* THE PRESET'S PATTERN (task 08, 54): a sound's, stored with it (EDITED sees it, SAVE keeps it; no macro, no MUTATE),
 * 0 none or a slot of the pattern bank; recalled with the sound only when PATTERN RECALL (55) says so, never as a
 * browse's side effect. PATTERN RECALL is the instrument's, as the clock set-up: presets, REVERT, RECALL and MUTATE leave
 * it, EDITED does not see it, the state at the last SAVE brings it back. A record of 54 (task 07) or fewer: none, SOUND
 * ONLY (INIT's) */
enum { PRM_ARP = 45, PRM_SYNC = 46, PRM_DIV = 47, PRM_ARPBPM = 48, PRM_MBPM = 49, PRM_ASYNC = 50, PRM_PSYNC = 51,
       PRM_USYNC = 52, PRM_UDIV = 53, PRM_PLINK = 54, PRM_FOLLOW = 55 };
#define PRM_N_V10 49                          /* the parameters before task 07 (v1.0 .. 3f52652) */
#define PRM_N_V11 54                          /* before task 08 (f2d734b) */
static int prm_global(int32_t i) { return (i >= PRM_ARP && i <= PRM_UDIV) || i == PRM_FOLLOW; }
#define MACROS EASEL_PR_MACROS
#define MSLOTS EASEL_PR_ASSIGN
static const char *const MACRO_NAME[MACROS] = {"TIMBRE", "MOTION", "RANDOM", "SPACE"};

static int16_t prm_boot[PRM_N];               /* the values at power-on: the INIT preset's */
static int16_t prm_base[PRM_N];               /* what the knobs set (a preset's values) */
static int16_t prm_eff[PRM_N];                /* what prm_sync last wrote: base + the macros, clamped */
static uint8_t prm_booted;
static easel_pr_assign_t mac_as[MACROS][MSLOTS];   /* the macros' targets (main loop) */
static int32_t mac_pos[MACROS];               /* their positions, 0..100 % */
static uint32_t pr_seed = RND_SEED;           /* the random values' seed (a preset's: its draws, from its loading) */

static int32_t prm_lo(int32_t i) { return PRM_T[i].unit == PU_OSC ? OSC_PARAM[PRM_T[i].arg].lo : PRM_T[i].lo; }
static int32_t prm_hi(int32_t i) { return PRM_T[i].unit == PU_OSC ? OSC_PARAM[PRM_T[i].arg].hi : PRM_T[i].hi; }
static int32_t prm_clamp(int32_t i, int32_t v) { return clamp(v, prm_lo(i), prm_hi(i)); }

static int32_t mac_offset(int32_t i)          /* the macros' offset on parameter i now (rounded, not clamped) */
{
    int32_t m, s, off = 0, span = prm_hi(i) - prm_lo(i);
    for (m = 0; m < (int32_t)MACROS; m++)
        for (s = 0; s < (int32_t)MSLOTS; s++)
            if (mac_as[m][s].target == i + 1) {
                int32_t x = (int32_t)mac_as[m][s].depth * mac_pos[m] * span;   /* x 1/10000 */
                off += (x >= 0 ? x + 5000 : x - 5000) / 10000;
            }
    return off;
}

/* main loop, every frame: a knob's step into the base, then every parameter base + the macros, written if it moved */
/* LOADING WITHOUT A STEP: a preset's continuous values (%, the PM index with the modulator's ratio and free frequency,
 * the pitch modulations, the pulse width, the fine tune) reach their new values in PR_RAMP frames (about 130 ms) after
 * a load (a recall, a mutation), together: as a knob turned fast would, not in
 * one block: the engine applies a knob's value per block, and a jump of the fold or the PM index is a click. Modes,
 * routes, times and the matrix (its own 10 ms ramps) change at once */
#define PR_RAMP 8
static uint8_t prm_ramp;                      /* frames of the load's glide left */
static int prm_glides(int32_t i)
{
    uint8_t u = PRM_T[i].unit, a = PRM_T[i].arg;
    /* (the ratio with the PM index: one jumping while the other glides is, for 130 ms, brighter than either end) */
    return u == PU_PCT || u == PU_PM || u == PU_ST || u == PU_RATIO ||
           (u == PU_OSC && (a == P_PITCH_MOD || a == P_TIM_MOD || a == P_PW || a == P_MOD_FINE || a == P_MOD_NOTE));
}

static void prm_sync(void)
{
    int32_t i;
    for (i = 0; i < PRM_N; i++) {
        int32_t v = *PRM_T[i].v, e, off = mac_offset(i), moved = v != prm_eff[i];
        if (moved)                            /* a knob (or a page) moved it: the base moves by as much */
            prm_base[i] = (int16_t)prm_clamp(i, prm_base[i] + v - prm_eff[i]);
        e = prm_clamp(i, prm_base[i] + off);
        if (moved && off && e == prm_eff[i])  /* the base at its end, the macro still adds: said, not silently undone */
            app_say("MACRO HOLDS", PRM_T[i].name ? PRM_T[i].name : "IT");
        if (prm_ramp && !moved && prm_glides(i) && e != prm_eff[i]) {   /* a load's glide: a share of the way */
            int32_t d = e - prm_eff[i];
            e = prm_eff[i] + (d > 0 ? (d + prm_ramp - 1) / prm_ramp : -((-d + prm_ramp - 1) / prm_ramp));
        }
        prm_eff[i] = (int16_t)e;
        if (v != e)
            *PRM_T[i].v = e;
    }
    if (prm_ramp)
        prm_ramp--;
}

/* the presets: INIT (the state at power-on), 32 factory slots (in the firmware: read only), 64 user slots (the flash:
 * OBJ_BANK0..4, 13 a bank). A preset in use: its kind and number, its name, and clean: the CRC of its record as loaded
 * or saved, so EDITED is exactly "the edit buffer differs from it" (turning a knob back clears it) */
enum { PK_INIT, PK_FACT, PK_USER, PK_KINDS };
static const char *const PK_NAME[PK_KINDS] = {"INIT", "FACTORY", "USER"};
#define FACT_N 32
#define USER_N 64
#define USER_BANKS 5
/* the factory slots: FACTORY COLLECTION 01 (app/easel_factory.h), 32 sounds. The host simulator's tests keep their
 * eight TEST presets in the factory slots instead (fixtures: what the tests and their WAVs were made with), unless a
 * script asks for the collection ("factory collection"); the device firmware holds no TEST preset */
#include "easel_factory.h"
typedef char fc_fits[(int32_t)(sizeof FC / sizeof FC[0]) == FACT_N && Q_COUNT == 48 ? 1 : -1];
#ifdef PLAT_HOST
#define FIX_N 8
static const char *const FIX_NAME[FIX_N] = {"TEST PLUCK", "TEST DRONE", "TEST PULSER", "TEST RANDOM", "TEST SEQ",
                                            "TEST MATRIX", "TEST MACROS", "TEST REVERB"};
static uint8_t pr_fixtures = 1;               /* 1: the TEST fixtures in the factory slots (the tests' default) */
#else
#define pr_fixtures 0
#endif
static const char *fact_name(int32_t n)       /* factory slot n's name, 0: none there */
{
    if (n < 0 || n >= FACT_N)
        return 0;
#ifdef PLAT_HOST
    if (pr_fixtures)
        return n < FIX_N ? FIX_NAME[n] : 0;
#endif
    return FC[n].name;
}
enum { PS_EMPTY = EASEL_PR_EMPTY, PS_OK = EASEL_PR_OK, PS_BAD = EASEL_PR_BAD };
static int text_same(const char *a, const char *b);
static uint32_t pst_last;                     /* the state as the flash holds it (pst_have), its signature (pst_sig):
                                               * SAVE writes it only if it changed */
static uint8_t pst_have;
static int32_t pst_follow;                    /* PATTERN RECALL as the state in the flash holds it (SETTINGS: SAVED) */
static uint8_t pr_kind, pr_mod;               /* the preset in use; its edit buffer differs from its stored form */
static int32_t pr_num;
static uint32_t pr_clean;
static char pr_name[EASEL_PR_NAME];
static uint8_t pr_ust[USER_N];                /* each user slot: PS_EMPTY / PS_OK / PS_BAD (a bank's records, cached) */
static char pr_uname[USER_N][EASEL_PR_NAME];   /* (pr_name_set writes EASEL_PR_NAME bytes) */
static uint8_t pr_bank_st[USER_BANKS];        /* 0 absent (never written), 1 ours, 2 unreadable (refused for writing) */
static uint8_t pr_buf[EASEL_PR_BANK_BYTES];   /* a bank, read and written whole */
static uint8_t pr_rec[EASEL_PR_REC];
static easel_preset_t pr_a, pr_b;             /* (static: no copy of 260 bytes on the main loop's stack) */
static int32_t pr_last_rc, pr_writes;         /* the last store write's result; bank / state writes made */

static void pr_name_set(char *d, const char *s)
{
    uint32_t i;
    for (i = 0; i < EASEL_PR_NAME; i++)
        d[i] = 0;
    for (i = 0; s && s[i] && i < EASEL_PR_NAME_MAX; i++)
        d[i] = s[i];
    easel_pr_name_clean(d);
}

static void pr_init_preset(easel_preset_t *p)   /* INIT: the power-on values, the macros' first targets */
{
    uint32_t i, j;
    pr_name_set(p->name, "INIT");
    p->nparams = (uint8_t)PRM_N;
    for (i = 0; i < EASEL_PR_PARAMS; i++)
        p->p[i] = i < (uint32_t)PRM_N ? prm_boot[i] : 0;
    p->wave = 0;
    p->seq_pulses = 0x1Fu;
    for (i = 0; i < EASEL_PR_CORDS; i++)
        p->cord[i].src = p->cord[i].dst = p->cord[i].state = 0, p->cord[i].depth = 0;
    for (i = 0; i < MACROS; i++) {
        for (j = 0; j < MSLOTS; j++)
            p->as[i][j].target = 0, p->as[i][j].depth = 0;
        p->mpos[i] = 0;
    }
    p->as[0][0].target = PRM_FOLD + 1, p->as[0][0].depth = 100;      /* TIMBRE: the fold */
    p->as[1][0].target = PRM_PERIOD + 1, p->as[1][0].depth = -100;   /* MOTION: the pulser, faster */
    p->as[2][0].target = PRM_RNDTIM + 1, p->as[2][0].depth = 100;    /* RANDOM: random -> timbre */
    p->as[3][0].target = PRM_REVERB + 1, p->as[3][0].depth = 100;    /* SPACE: the reverb */
    p->seed = RND_SEED;
}

static void pr_set_cord(easel_preset_t *p, int k, int s, int d, int depth)
{
    p->cord[k].src = (uint8_t)s, p->cord[k].dst = (uint8_t)d, p->cord[k].state = PAT_ON, p->cord[k].depth = (int8_t)depth;
}

/* a collection's preset: INIT, then what it changes; its own macros (INIT's replaced), cords, seed */
static void pr_fc_preset(int32_t n, easel_preset_t *p)
{
    const fc_t *f = &FC[n];
    uint32_t i, j;
    pr_init_preset(p);
    pr_name_set(p->name, f->name);
    p->wave = f->wave;
    p->seq_pulses = f->pulses;
    p->seed = f->seed;
    for (i = 0; i < sizeof f->p / sizeof f->p[0] && f->p[i].q; i++)
        p->p[f->p[i].q - 1u] = f->p[i].v;
    for (i = 0; i < sizeof f->c / sizeof f->c[0] && f->c[i].s; i++)
        pr_set_cord(p, (int)i, f->c[i].s - 1, f->c[i].d, f->c[i].depth);
    for (i = 0; i < MACROS; i++) {
        for (j = 0; j < MSLOTS; j++) {
            p->as[i][j].target = f->m[i][j].q;   /* (a number + 1: the record's own way) */
            p->as[i][j].depth = f->m[i][j].q ? f->m[i][j].depth : 0;
        }
        p->mpos[i] = f->pos[i];
    }
}

static int pr_fact_preset(int32_t n, easel_preset_t *p)   /* 1: a preset there */
{
    if (!fact_name(n))
        return 0;
    if (!pr_fixtures) {
        pr_fc_preset(n, p);
        return 1;
    }
#ifdef PLAT_HOST
    /* the TEST fixtures: technical presets for the tests (the host's only) */
    pr_init_preset(p);
    pr_name_set(p->name, FIX_NAME[n]);
    p->seed = 0x7E570000u + (uint32_t)n;
    switch (n) {
    case 0:  p->p[14] = LPG_BOTH; p->p[13] = 13; break;                                /* PLUCK: LPG 1 both, 200 ms */
    case 1:  p->p[2] = 30; p->p[1] = 10; p->p[37] = 40; p->p[38] = 9; break;            /* DRONE: fold, PM, reverb */
    case 2:  p->p[20] = EASEL_PULSER_CYCLE; p->p[23] = TRIG_PULSE; p->p[14] = LPG_VCA; break;   /* PULSER */
    case 3:  p->p[20] = EASEL_PULSER_CYCLE; p->p[23] = TRIG_PULSE; p->p[14] = LPG_BOTH;  /* RANDOM: pitch, timbre */
             p->p[25] = 7; p->p[26] = 40; break;
    case 4:  p->p[20] = EASEL_PULSER_CYCLE; p->p[23] = TRIG_PULSE; p->p[14] = LPG_VCA;   /* SEQ: an octave over 5 */
             p->p[28] = ADV_PULSE; p->p[30] = 12; break;
    case 5:  p->p[20] = EASEL_PULSER_CYCLE; pr_set_cord(p, 0, EASEL_MX_SRC_ENV, EASEL_MX_DST_PM, 40);   /* MATRIX */
             pr_set_cord(p, 1, EASEL_MX_SRC_RND1, EASEL_MX_DST_TIMBRE, 30); break;
    case 6:  p->as[0][1].target = 3 + 1; p->as[0][1].depth = 40;                         /* MACROS: two targets each */
             p->as[3][1].target = 38 + 1; p->as[3][1].depth = 60; p->mpos[0] = 50; break;
    default: p->p[37] = 60; p->p[38] = 10; p->p[39] = 30; break;                         /* REVERB */
    }
#endif
    return 1;
}

static void pr_capture(easel_preset_t *p, const char *name)   /* the edit buffer as a preset */
{
    uint32_t i, j;
    pr_name_set(p->name, name);
    p->nparams = (uint8_t)PRM_N;
    for (i = 0; i < EASEL_PR_PARAMS; i++)
        p->p[i] = i < (uint32_t)PRM_N ? prm_base[i] : 0;
    p->wave = set.wave;
    p->seq_pulses = 0;
    for (i = 0; i < EASEL_SEQ_STAGES; i++)
        p->seq_pulses |= (uint8_t)((seq_pulse_on[i] ? 1u : 0u) << i);
    for (i = 0; i < EASEL_PR_CORDS; i++) {
        p->cord[i].state = pat_state[i];
        p->cord[i].src = (uint8_t)pat_src[i];
        p->cord[i].dst = (uint8_t)pat_dst[i];
        p->cord[i].depth = pat_depth[i];
    }
    for (i = 0; i < MACROS; i++) {
        for (j = 0; j < MSLOTS; j++)
            p->as[i][j] = mac_as[i][j];
        p->mpos[i] = (uint8_t)mac_pos[i];
    }
    p->seed = pr_seed;
}

static uint32_t pr_crc(const easel_preset_t *p)   /* (the clock set-up left out: EDITED and SNAPSHOT's "the same" are
                                                   * the sound's; as INIT's values) */
{
    int32_t i;
    easel_pr_encode(p, pr_rec);
    for (i = 0; i < PRM_N; i++)
        if (prm_global(i)) {
            pr_rec[22 + 2 * i] = (uint8_t)prm_boot[i];
            pr_rec[23 + 2 * i] = (uint8_t)((uint16_t)prm_boot[i] >> 8);
        }
    return easel_pr_crc32(pr_rec, EASEL_PR_BODY);   /* (the body: over the record with its own CRC, any CRC is one constant) */
}
static uint32_t pr_crc_rec(const uint8_t *rec)   /* a stored record of 49 parameters or more, its clean CRC as the
                                                  * firmware that wrote it took it: the instrument's parameters it held
                                                  * as INIT's (v1.0: 45..48; task 07: 45..53; now 45..53 and 55) */
{
    int32_t i;
    for (i = 0; i < (int32_t)EASEL_PR_BODY; i++)
        pr_rec[i] = rec[i];
    for (i = 0; i < PRM_N && i < (int32_t)rec[20]; i++)
        if (prm_global(i)) {
            pr_rec[22 + 2 * i] = (uint8_t)prm_boot[i];
            pr_rec[23 + 2 * i] = (uint8_t)((uint16_t)prm_boot[i] >> 8);
        }
    return easel_pr_crc32(pr_rec, EASEL_PR_BODY);
}

/* a preset into the edit buffer, each value into its range (a parameter past the stored count: INIT's; a macro's target
 * that is not a macro's: none), all at once (the audio interrupt held off for the writes: one block sees the old
 * preset, the next the new, never half of each). Through the knobs' own paths: the engine's smoothing, the matrix's
 * ramps and the LPG's crossfades as for a knob; nothing reset (the voice, the springs, the pulser run on); the random
 * generator reseeded (its held values kept) */
enum { PA_GLIDE = 1, PA_KEEP = 2, PA_GLOBALS = 4 };   /* pr_apply: the continuous values over PR_RAMP frames; the name
                                       * and the random generator kept (SNAPSHOT's RECALL, MUTATE: not a preset loaded);
                                       * the clock set-up applied too (only the state at power-on) */
static void pr_apply(const easel_preset_t *p, int flags)
{
    int32_t i, j, v[EASEL_PR_PARAMS];
    uint32_t f;
    for (i = 0; i < PRM_N; i++)               /* (the clock set-up: kept, unless at power-on) */
        v[i] = prm_global(i) && !(flags & PA_GLOBALS) ? prm_base[i]
                                                      : prm_clamp(i, i < (int32_t)p->nparams ? p->p[i] : prm_boot[i]);
    f = plat_lock();
    for (i = 0; i < (int32_t)MACROS; i++) {
        for (j = 0; j < (int32_t)MSLOTS; j++) {
            int32_t t = p->as[i][j].target;
            mac_as[i][j].target = (uint8_t)(t >= 1 && t <= PRM_N && PRM_T[t - 1].name ? t : 0);
            mac_as[i][j].depth = mac_as[i][j].target ? (int8_t)clamp(p->as[i][j].depth, -100, 100) : 0;
        }
        mac_pos[i] = clamp(p->mpos[i], 0, 100);
    }
    for (i = 0; i < PRM_N; i++) {             /* the base, and the engine's values from it (as prm_sync) */
        prm_base[i] = (int16_t)v[i];
        if ((flags & PA_GLIDE) && prm_glides(i))
            continue;                         /* (prm_sync takes it there) */
        prm_eff[i] = (int16_t)prm_clamp(i, v[i] + mac_offset(i));
        *PRM_T[i].v = prm_eff[i];
    }
    prm_ramp = (flags & PA_GLIDE) ? PR_RAMP : 0;
    for (i = 0; i < (int32_t)EASEL_PR_CORDS; i++) {
        uint8_t st = p->cord[i].state < PAT_STATES ? p->cord[i].state : PAT_EMPTY;
        pat_src[i] = (int8_t)(st != PAT_EMPTY && p->cord[i].src < EASEL_MX_SRC_COUNT ? p->cord[i].src : 0);
        pat_dst[i] = (int8_t)(st != PAT_EMPTY && p->cord[i].dst < EASEL_MX_DST_COUNT ? p->cord[i].dst : 0);
        pat_depth[i] = (int8_t)(st != PAT_EMPTY ? clamp(p->cord[i].depth, -100, 100) : 0);
        pat_state[i] = st;
    }
    for (i = 0; i < (int32_t)EASEL_SEQ_STAGES; i++)
        seq_pulse_on[i] = (uint8_t)(p->seq_pulses >> i & 1u);
    set.wave = (uint8_t)(p->wave < WAVES ? p->wave : 0);   /* (the settings' copy too: a SAVE keeps them in step) */
    pr_seed = p->seed;
    if (!(flags & PA_KEEP)) {                 /* a preset: its draws from its loading */
        rnd_seed_val = p->seed;
        rnd_seed_req = 1;
    }
    plat_unlock(f);
    if (!(flags & PA_KEEP))
        pr_name_set(pr_name, p->name);
}

/* the store */
static uint8_t *pr_bank_read(int32_t b)       /* bank b into pr_buf: its state (pr_bank_st); 0 = not usable */
{
    int n = plat_store_load(OBJ_BANK0 + (uint32_t)b, pr_buf, sizeof pr_buf);
    if (n < 0) {                              /* never written: a new bank, every slot empty */
        easel_pr_bank_init(pr_buf, (uint32_t)b);
        pr_bank_st[b] = 0;
        return pr_buf;
    }
    pr_bank_st[b] = easel_pr_bank_check(pr_buf, (uint32_t)n, (uint32_t)b) ? 1u : 2u;
    return pr_bank_st[b] == 1u ? pr_buf : 0;
}

static void pr_scan(void)                     /* the user slots' states and names, from the flash */
{
    int32_t b, s;
    for (b = 0; b < USER_BANKS; b++) {
        uint8_t *bk = pr_bank_read(b);
        for (s = 0; s < (int32_t)EASEL_PR_PER_BANK; s++) {
            int32_t u = b * (int32_t)EASEL_PR_PER_BANK + s;
            if (u >= USER_N)
                break;
            pr_ust[u] = !bk ? (uint8_t)PS_BAD : (uint8_t)easel_pr_decode(easel_pr_bank_rec(bk, (uint32_t)s), &pr_b);
            pr_name_set(pr_uname[u], pr_ust[u] == PS_OK ? pr_b.name : "");
        }
    }
}

static int pr_get(int32_t kind, int32_t num, easel_preset_t *p)   /* a stored preset: 1 found */
{
    if (kind == PK_INIT) {
        pr_init_preset(p);
        return 1;
    }
    if (kind == PK_FACT)
        return pr_fact_preset(num, p);
    if (num < 0 || num >= USER_N || pr_ust[num] != PS_OK || !pr_bank_read(num / (int32_t)EASEL_PR_PER_BANK))
        return 0;
    if (easel_pr_decode(easel_pr_bank_rec(pr_buf, (uint32_t)(num % (int32_t)EASEL_PR_PER_BANK)), p) != EASEL_PR_OK) {
        pr_ust[num] = PS_BAD;                 /* (it went bad since the scan) */
        return 0;
    }
    return 1;
}

static void rp_cancel(void);
static int pr_load(int32_t kind, int32_t num) /* a preset in use: 1 done */
{
    if (!pr_get(kind, num, &pr_a))
        return 0;
    pr_apply(&pr_a, PA_GLIDE);
    rp_cancel();                              /* (RANDOM PATCH: EVOLVE stopped, nothing gliding: the preset as it is) */
    pr_kind = (uint8_t)kind;
    pr_num = kind == PK_INIT ? 0 : num;
    pr_capture(&pr_b, pr_name);               /* clean: the buffer as it now is (each value as it went in) */
    pr_clean = pr_crc(&pr_b);
    pr_mod = 0;
    return 1;
}

#define PST_BYTES (12u + EASEL_PR_REC + 4u)
static uint8_t pst_buf[PST_BYTES];

/* the state (OBJ_PSTATE), at each SAVE: the preset in use, its clean CRC and the edit buffer whole (edits included),
 * so a power-on comes back to what was there at the last SAVE: "EPST", version, kind, number, flags, clean, record,
 * CRC-32 of the rest */
/* the state's signature: the CRC of its header and its record's body. (Not the state's own CRC: that one runs over the
 * record's CRC too, and a CRC over data followed by the data's own CRC is one constant whatever the data: it sees
 * only the header. The record's body is what the edits change) */
static uint32_t pst_sig(const uint8_t *b) { return easel_pr_crc32(b, 12u + EASEL_PR_BODY); }
static int pr_state_save(void)
{
    uint32_t c, g;
    pst_buf[0] = 'E', pst_buf[1] = 'P', pst_buf[2] = 'S', pst_buf[3] = 'T';
    pst_buf[4] = (uint8_t)EASEL_PR_VERSION;
    pst_buf[5] = pr_kind;
    pst_buf[6] = (uint8_t)pr_num;
    pst_buf[7] = 0;
    pst_buf[8] = (uint8_t)pr_clean, pst_buf[9] = (uint8_t)(pr_clean >> 8);
    pst_buf[10] = (uint8_t)(pr_clean >> 16), pst_buf[11] = (uint8_t)(pr_clean >> 24);
    pr_capture(&pr_b, pr_name);
    easel_pr_encode(&pr_b, pst_buf + 12);
    c = easel_pr_crc32(pst_buf, PST_BYTES - 4u);
    pst_buf[PST_BYTES - 4u] = (uint8_t)c, pst_buf[PST_BYTES - 3u] = (uint8_t)(c >> 8);
    pst_buf[PST_BYTES - 2u] = (uint8_t)(c >> 16), pst_buf[PST_BYTES - 1u] = (uint8_t)(c >> 24);
    if (ptn_busy())                           /* (as pr_user_write) */
        return pr_last_rc = -9;
    g = pst_sig(pst_buf);
    if (pst_have && g == pst_last)            /* the same as stored: nothing written */
        return pr_last_rc = 0;
    pr_writes++;
    pr_last_rc = app_store_save(OBJ_PSTATE, pst_buf, PST_BYTES);
    if (pr_last_rc == 0)
        pst_last = g, pst_have = 1, pst_follow = pr_follow;
    return pr_last_rc;
}

/* A STATE FROM BEFORE v1.0 (9d2442f and earlier: a record of 48 parameters): its clean CRC was taken the earlier way,
 * over the record whole (the arpeggiator and the clock in it), so it cannot be set against this firmware's. Its own
 * test, once, at power-on: the edit buffer as stored is the clean form exactly when its CRC is that one (not edited); else
 * the edits are real, or were only the clock set-up's (now the instrument's): the clean form made again from the preset
 * as stored, as a load makes it (then the state again on top), and EDITED as it is now. A preset not there to read
 * (damaged, gone): EDITED kept. Nothing written: the next SAVE writes the state this firmware's way */
/* THE CLOCK OF A STATE FROM BEFORE TASK 07 (fewer than 54 parameters; the five new ones came as INIT's: FREE, 120 BPM,
 * the pulser on the ARP's DIVISION): its SYNC MIDI (46) had the arpeggiator, the pattern and the pulser on the MIDI
 * clock, the pulser at the ARP's DIVISION; now the master's SOURCE MIDI and the three on it, so it plays as it did.
 * SYNC INT: the three FREE, as they ran. Nothing written: the next SAVE writes it this firmware's way */
static void prm_global_set(int32_t i, int32_t v)
{
    prm_base[i] = prm_eff[i] = (int16_t)prm_clamp(i, v);
    *PRM_T[i].v = prm_eff[i];
}
static void pr_clock_migrate(void)
{
    if (prm_base[PRM_SYNC] != SYNC_MIDI)
        return;
    prm_global_set(PRM_ASYNC, ES_CLOCK);
    prm_global_set(PRM_PSYNC, ES_CLOCK);
    prm_global_set(PRM_USYNC, ES_CLOCK);
    prm_global_set(PRM_UDIV, 0);
}

/* A STATE OF 49 PARAMETERS (v1.0 .. 3f52652, before task 07's five): its clean CRC was taken with the clock set-up
 * 45..48 as INIT's but over 49 parameters, so it is checked that way (pr_crc_rec), then the same as above. A STATE OF
 * 54 (task 07, f2d734b): the same, its clean CRC over 54 (45..53 as INIT's); the preset's pattern none, PATTERN RECALL
 * SOUND ONLY. A FACTORY PRESET RENAMED SINCE (task 08: 03 BUCHLA DNA is VOLTAGE DNA, the sound the same): the name is the
 * firmware's (set before this: the clean form taken with it); saved unedited, it is still not edited */
static void pr_state_migrate(const uint8_t *rec, uint32_t legacy_clean)
{
    uint32_t c = rec[20] >= (uint8_t)PRM_N_V10 ? pr_crc_rec(rec) : easel_pr_crc32(rec, EASEL_PR_BODY);
    if (c == legacy_clean) {                  /* saved unedited */
        pr_capture(&pr_b, pr_name);
        pr_clean = pr_crc(&pr_b);
        return;
    }
    if (pr_get(pr_kind, pr_num, &pr_b)) {     /* (pr_a: the state, decoded; applied again after) */
        pr_apply(&pr_b, PA_KEEP);
        pr_capture(&pr_b, pr_name);
        pr_clean = pr_crc(&pr_b);
        pr_apply(&pr_a, PA_GLOBALS);
    } else {
        pr_capture(&pr_b, pr_name);
        pr_clean = ~pr_crc(&pr_b);
    }
}

static int pr_state_load(void)                /* at power-on: 1 the state back (else INIT, and the settings' wave) */
{
    uint32_t c;
    if (plat_store_load(OBJ_PSTATE, pst_buf, PST_BYTES) != (int)PST_BYTES || pst_buf[0] != 'E' || pst_buf[1] != 'P' ||
        pst_buf[2] != 'S' || pst_buf[3] != 'T' || pst_buf[4] != EASEL_PR_VERSION || pst_buf[5] >= PK_KINDS)
        return 0;
    c = pst_buf[PST_BYTES - 4u] | (uint32_t)pst_buf[PST_BYTES - 3u] << 8 | (uint32_t)pst_buf[PST_BYTES - 2u] << 16 |
        (uint32_t)pst_buf[PST_BYTES - 1u] << 24;
    if (c != easel_pr_crc32(pst_buf, PST_BYTES - 4u) || easel_pr_decode(pst_buf + 12, &pr_a) != EASEL_PR_OK ||
        (pst_buf[5] == PK_FACT && pst_buf[6] >= FACT_N) || (pst_buf[5] == PK_USER && pst_buf[6] >= USER_N))
        return 0;
    pr_apply(&pr_a, PA_GLOBALS);              /* (at power-on: before the engine runs, all at once; the clock set-up as
                                               * it was at the last SAVE) */
    pr_kind = pst_buf[5];
    pr_num = pst_buf[6];
    pr_clean = pst_buf[8] | (uint32_t)pst_buf[9] << 8 | (uint32_t)pst_buf[10] << 16 | (uint32_t)pst_buf[11] << 24;
    if (pst_buf[5] == PK_FACT && fact_name(pr_num) && !text_same(pr_name, fact_name(pr_num))) {
        char fn[EASEL_PR_NAME];               /* (a factory preset renamed since: the firmware's name) */
        pr_name_set(fn, fact_name(pr_num));
        if (!text_same(pr_name, fn)) {
            pr_name_set(pr_name, fn);
            pr_state_migrate(pst_buf + 12, pr_clean);
        }
    } else if (pr_a.nparams < (uint8_t)PRM_N) /* an earlier firmware's state: its clean CRC its way */
        pr_state_migrate(pst_buf + 12, pr_clean);
    if (pr_a.nparams < (uint8_t)PRM_N_V11)    /* (before task 07: its clock) */
        pr_clock_migrate();
    pst_last = pst_sig(pst_buf);              /* (the state as stored: a SAVE with nothing changed writes nothing) */
    pst_have = 1;
    pst_follow = pr_follow;
    return 1;
}

/* user slot u's record set to the edit buffer under name (SAVE, SAVE AS): its bank read, the one record changed,
 * the bank written whole (the store keeps the copy before until the new one is complete). An unreadable bank is not
 * written over (its presets may be a newer firmware's). 0 ok; -2 unreadable bank; else the store's error */
static int pr_user_write(int32_t u, const char *name)
{
    int32_t b = u / (int32_t)EASEL_PR_PER_BANK, rc;
    uint8_t *bk;
    if (u < 0 || u >= USER_N)
        return -1;
    if (ptn_busy())                           /* (never while the pattern plays or records: the callers say so first) */
        return -9;
    if (!(bk = pr_bank_read(b)))
        return pr_last_rc = -2;
    pr_capture(&pr_b, name);
    easel_pr_encode(&pr_b, easel_pr_bank_rec(bk, (uint32_t)(u % (int32_t)EASEL_PR_PER_BANK)));
    pr_writes++;
    rc = pr_last_rc = app_store_save(OBJ_BANK0 + (uint32_t)b, bk, EASEL_PR_BANK_BYTES);
    if (rc)
        return rc;
    pr_bank_st[b] = 1;
    pr_ust[u] = PS_OK;
    pr_name_set(pr_uname[u], pr_b.name);
    pr_kind = PK_USER;
    pr_num = u;
    pr_name_set(pr_name, pr_b.name);
    pr_clean = pr_crc(&pr_b);
    pr_mod = 0;
    return 0;
}

/* RENAME (task 08): user slot u's stored name, nothing else of it (its sound, its pattern as stored; the edit buffer's
 * edits kept as edits). The preset in use: its name too, and EDITED exactly as it was: the clean CRC moved by the name's
 * change alone (the CRC is affine: crc(C ^ D) = crc(C) ^ crc(X) ^ crc(X ^ D) for any X of the same length; X the buffer
 * under the old name, X ^ D under the new). 0 ok; -1 no preset there; -2 unreadable; -9 busy; else the store's error */
static int pr_user_rename(int32_t u, const char *name)
{
    int32_t b = u / (int32_t)EASEL_PR_PER_BANK, rc;
    uint8_t *bk, *r;
    char nm[EASEL_PR_NAME];
    if (u < 0 || u >= USER_N || pr_ust[u] != PS_OK)
        return -1;
    if (ptn_busy())
        return -9;
    if (!(bk = pr_bank_read(b)))
        return pr_last_rc = -2;
    r = easel_pr_bank_rec(bk, (uint32_t)(u % (int32_t)EASEL_PR_PER_BANK));
    if (easel_pr_decode(r, &pr_b) != EASEL_PR_OK) {
        pr_ust[u] = PS_BAD;
        return pr_last_rc = -2;
    }
    pr_name_set(nm, name);
    pr_name_set(pr_b.name, nm);
    easel_pr_encode(&pr_b, r);
    pr_writes++;
    rc = pr_last_rc = app_store_save(OBJ_BANK0 + (uint32_t)b, bk, EASEL_PR_BANK_BYTES);
    if (rc)
        return rc;
    pr_name_set(pr_uname[u], nm);
    if (pr_kind == PK_USER && pr_num == u) {
        uint32_t x;
        pr_capture(&pr_b, pr_name);
        x = pr_crc(&pr_b);
        pr_capture(&pr_b, nm);
        pr_clean ^= x ^ pr_crc(&pr_b);
        pr_name_set(pr_name, nm);
    }
    return 0;
}

/* DELETE (task 08): user slot u empty. The preset in use: its sound stays (the buffer), EDITED (not stored now): SAVE
 * writes it back to its slot, until another preset is loaded. 0 ok; else as RENAME */
static int pr_user_delete(int32_t u)
{
    int32_t b = u / (int32_t)EASEL_PR_PER_BANK, rc;
    uint8_t *bk;
    if (u < 0 || u >= USER_N || pr_ust[u] != PS_OK)
        return -1;
    if (ptn_busy())
        return -9;
    if (!(bk = pr_bank_read(b)))
        return pr_last_rc = -2;
    easel_pr_encode_empty(easel_pr_bank_rec(bk, (uint32_t)(u % (int32_t)EASEL_PR_PER_BANK)));
    pr_writes++;
    rc = pr_last_rc = app_store_save(OBJ_BANK0 + (uint32_t)b, bk, EASEL_PR_BANK_BYTES);
    if (rc)
        return rc;
    pr_ust[u] = PS_EMPTY;
    pr_name_set(pr_uname[u], "");
    return 0;
}

static void pr_track(void)                    /* main loop, every frame: EDITED, from the edit buffer's CRC (a user
                                               * preset in use whose slot is empty, DELETE: not stored, edited) */
{
    pr_capture(&pr_b, pr_name);
    pr_mod = pr_crc(&pr_b) != pr_clean || (pr_kind == PK_USER && pr_ust[pr_num] == PS_EMPTY);
}

static void pr_boot(void)                     /* app_init: the flash read, then the state at the last SAVE */
{
    int32_t i;
    if (!prm_booted) {                        /* (the power-on values, once: INIT) */
        for (i = 0; i < PRM_N; i++)
            prm_boot[i] = (int16_t)prm_clamp(i, *PRM_T[i].v);
        prm_booted = 1;
    }
    for (i = 0; i < PRM_N; i++)
        prm_base[i] = prm_eff[i] = (int16_t)*PRM_T[i].v;
    pr_init_preset(&pr_a);                    /* the macros as INIT's, at 0: the knobs' values as they are */
    for (i = 0; i < (int32_t)(MACROS * MSLOTS); i++)
        mac_as[i / MSLOTS][i % MSLOTS] = pr_a.as[i / MSLOTS][i % MSLOTS];
    pr_scan();
    pst_have = 0;                             /* (no state read yet: the first SAVE writes one) */
    pst_follow = 0;
    if (!pr_state_load()) {                   /* no state (a first start, an older firmware's flash) or a bad one:
                                               * INIT, the settings' wave kept (as before the presets) */
        pr_kind = PK_INIT;
        pr_num = 0;
        pr_name_set(pr_name, "INIT");
        pr_clean = pr_crc(&pr_a);
    }
    pr_track();
}

/* the pattern in the store (OBJ_PATTERN, core/easel_pattern's record: the notes, MODE, DIVISION, TEMPO, LENGTH): read
 * at power-on (none, or a bad one: empty, LIVE, 1/16, 120 BPM), written by SAVE when it changed, only with the
 * transport stopped (ptn_busy). After the record (task 08), 8 bytes: 'P' 'N', its slot in the bank (0 none), 0, the
 * slot's record's CRC as loaded or saved (pn_clean): where it came from comes back at power-on. An earlier firmware's
 * record has none (NEW); an earlier firmware reading this one stops at the record (easel_pat_unpack takes the bytes it
 * needs; the store's load, as many as its buffer holds) */
#define PN_N 64
#define PN_BANKS 8
#define PN_TRAIL 8u
static uint8_t ptn_buf[EASEL_PAT_REC_MAX + PN_TRAIL];
static uint32_t ptn_urev, ptn_saved;          /* the main loop's changes (MODE .. TEMPO, LENGTH); the count saved */
static int32_t pn_cur, pn_next;               /* the pattern in use's slot + 1 (0: NEW: a take, a clear, an earlier
                                               * firmware's); the one asked for, on its way in (pn_request) */
static uint32_t pn_clean, pn_next_clean;      /* their records' CRCs as their slots hold them */
static int32_t ptn_saved_cur;                 /* OBJ_PATTERN's trailer as the flash holds it */
static uint32_t ptn_saved_clean;
static volatile int32_t ptn_wrote;            /* the last save's result (the tests) */
static uint32_t ptn_rev(void) { return ptn_urev + ptn_arev; }
static int ptn_dirty(void) { return ptn_rev() != ptn_saved; }

static void ptn_defaults(void)
{
    easel_pat_clear(&pat, PAT_STEPS_DEFAULT);
    ptn_mode_i = PAT_LIVE;
    ptn_div_i = 3;
    ptn_bpm = 120;
}

static void ptn_load(void)                    /* app_init: before the engine runs (nothing reads `pat` yet) */
{
    easel_pat_cfg_t c;
    int n = plat_store_load(OBJ_PATTERN, ptn_buf, sizeof ptn_buf);
    pn_cur = 0;
    pn_clean = 0;
    if (n <= 0 || !easel_pat_unpack(&pat, &c, ptn_buf, (uint32_t)n) || c.mode >= PAT_MODES ||
        c.div >= (uint8_t)CLK_DIV_N || c.tempo < PAT_BPM_MIN || c.tempo > PAT_BPM_MAX)
        ptn_defaults();
    else {
        uint32_t k = EASEL_PAT_REC_HEAD + 6u * pat.n;
        ptn_mode_i = c.mode;
        ptn_div_i = c.div;
        ptn_bpm = c.tempo;
        if (n >= (int)(k + PN_TRAIL) && ptn_buf[k] == 'P' && ptn_buf[k + 1u] == 'N' && ptn_buf[k + 2u] >= 1u &&
            ptn_buf[k + 2u] <= PN_N && ptn_buf[k + 3u] == 0) {
            pn_cur = ptn_buf[k + 2u];
            pn_clean = ptn_buf[k + 4u] | (uint32_t)ptn_buf[k + 5u] << 8 | (uint32_t)ptn_buf[k + 6u] << 16 |
                       (uint32_t)ptn_buf[k + 7u] << 24;
        }
    }
    ptn_saved = ptn_rev();
    ptn_saved_cur = pn_cur;
    ptn_saved_clean = pn_clean;
}

static int ptn_save(void)                     /* SAVE (the transport stopped): 0 written or nothing to write */
{
    easel_pat_cfg_t c;
    uint32_t n;
    if (!ptn_dirty() && pn_cur == ptn_saved_cur && pn_clean == ptn_saved_clean)
        return 0;
    if (ptn_busy())
        return ptn_wrote = -9;
    c.mode = (uint8_t)ptn_mode_i;
    c.div = (uint8_t)ptn_div_i;
    c.tempo = (uint8_t)ptn_bpm;
    n = easel_pat_pack(&pat, &c, ptn_buf);
    ptn_buf[n] = 'P';                         /* (its slot: the trailer) */
    ptn_buf[n + 1u] = 'N';
    ptn_buf[n + 2u] = (uint8_t)pn_cur;
    ptn_buf[n + 3u] = 0;
    ptn_buf[n + 4u] = (uint8_t)pn_clean, ptn_buf[n + 5u] = (uint8_t)(pn_clean >> 8);
    ptn_buf[n + 6u] = (uint8_t)(pn_clean >> 16), ptn_buf[n + 7u] = (uint8_t)(pn_clean >> 24);
    ptn_wrote = app_store_save(OBJ_PATTERN, ptn_buf, n + PN_TRAIL);
    if (ptn_wrote == 0) {
        ptn_saved = ptn_rev();
        ptn_saved_cur = pn_cur;
        ptn_saved_clean = pn_clean;
    }
    return ptn_wrote;
}

/* THE PATTERN BANK (task 08: OBJ_PBANK0..7, core/easel_pbank): 64 patterns, P01..P64, 8 a bank, each a record as
 * OBJ_PATTERN holds one (the notes, LENGTH, MODE, DIVISION, TEMPO): numbered, not named. The pattern in use knows its
 * slot (pn_cur) and the record's CRC as the slot holds it (pn_clean): EDITED exactly when it now packs otherwise (a
 * knob turned back: not edited). A take or a clear makes a NEW pattern (out of its slot: SAVE never puts another take
 * over the slot it came from). A slot's whole bank is read into pr_buf (the presets' buffer, used in turn), main loop
 * only. Written by SAVE (the pattern's slot, in place; on PATTERN, a NEW one into the first empty slot) and by SAVE
 * AS's pattern page (SAVE TO, DELETE), never with the transport running (ptn_busy). Loaded by ALGO on PATTERN or with a
 * preset (PATTERN RECALL): into pat_next, the audio's at once when stopped, at the loop's end while it plays */
typedef char pn_fits[EASEL_PB_BANK_BYTES <= EASEL_PR_BANK_BYTES && PN_N == PN_BANKS * (int)EASEL_PB_PER_BANK &&
                     OBJ_PBANK7 == OBJ_PBANK0 + PN_BANKS - 1 && OBJ_PBANK0 == OBJ_PATTERN + 1 ? 1 : -1];
static uint8_t pn_st[PN_N], pn_steps[PN_N], pn_notes[PN_N];   /* each slot: PS_*, its LENGTH and notes (shown) */
static uint8_t pn_bank_st[PN_BANKS];          /* 0 never written, 1 ours, 2 unreadable (refused for writing) */
static uint32_t pn_crc_at = 0xFFFFFFFFu, pn_crc_v;   /* the pattern in use's CRC, as it was at ptn_rev() == pn_crc_at */
static int32_t pn_last_rc, pn_writes;

static int pn_cfg_ok(const easel_pat_cfg_t *c)
{
    return c->mode < PAT_MODES && c->div < (uint8_t)CLK_DIV_N && c->tempo >= PAT_BPM_MIN && c->tempo <= PAT_BPM_MAX;
}
static void pn_cfg_now(easel_pat_cfg_t *c)
{
    c->mode = (uint8_t)ptn_mode_i;
    c->div = (uint8_t)ptn_div_i;
    c->tempo = (uint8_t)ptn_bpm;
}
static uint8_t *pn_bank_read(int32_t b)       /* bank b into pr_buf: its state (pn_bank_st); 0 = not usable */
{
    int n = plat_store_load(OBJ_PBANK0 + (uint32_t)b, pr_buf, sizeof pr_buf);
    if (n < 0) {                              /* never written: every slot empty */
        easel_pb_init(pr_buf, (uint32_t)b);
        pn_bank_st[b] = 0;
        return pr_buf;
    }
    pn_bank_st[b] = easel_pb_check(pr_buf, (uint32_t)n, (uint32_t)b) ? 1u : 2u;
    return pn_bank_st[b] == 1u ? pr_buf : 0;
}
static int pn_decode(const uint8_t *bk, int32_t slot, easel_pattern_t *p, easel_pat_cfg_t *c)   /* PS_*: a slot */
{
    int r = !bk ? EASEL_PB_BAD : easel_pb_get(bk, (uint32_t)slot % EASEL_PB_PER_BANK, p, c);
    return r == EASEL_PB_OK && !pn_cfg_ok(c) ? EASEL_PB_BAD : r;
}
static void pn_note(int32_t slot, int st, const easel_pattern_t *p)   /* a slot's state and what it holds, kept */
{
    pn_st[slot] = (uint8_t)st;
    pn_steps[slot] = st == PS_OK ? p->steps : 0;
    pn_notes[slot] = st == PS_OK ? p->n : 0;
}
static void pn_scan(void)                     /* app_init: every slot (decoded into pat_next: nothing waits yet) */
{
    int32_t b, s;
    for (b = 0; b < PN_BANKS; b++) {
        uint8_t *bk = pn_bank_read(b);
        for (s = 0; s < (int32_t)EASEL_PB_PER_BANK; s++) {
            int32_t k = b * (int32_t)EASEL_PB_PER_BANK + s;
            pn_note(k, pn_decode(bk, k, &pat_next, &pat_next_cfg), &pat_next);
        }
    }
}
static uint32_t pn_crc_now(void)              /* the pattern in use's record's CRC (again only when it changed) */
{
    uint32_t r = ptn_rev();
    if (r != pn_crc_at) {
        easel_pat_cfg_t c;
        pn_cfg_now(&c);
        pn_crc_at = r;
        pn_crc_v = easel_pb_crc(&pat, &c, ptn_buf);
    }
    return pn_crc_v;
}
static int pn_edited(void)                    /* the pattern in use differs from its slot (or its slot is gone) */
{
    return pn_cur && pat.n && (pn_st[pn_cur - 1] != PS_OK || pn_crc_now() != pn_clean);
}
static int pn_unsaved(void)                   /* a load would lose it: notes no slot holds as they are */
{
    return pat.n && (!pn_cur || pn_edited());
}
static void pn_detach(void)                   /* a NEW pattern (a take, a clear): out of its slot */
{
    pn_cur = 0;
    pn_clean = 0;
}
static void pn_adopt(void)                    /* main loop: a load the audio took: the pattern in use is that slot's */
{
    if (pn_next && !ptn_swap) {
        pn_cur = pn_next;
        pn_clean = pn_next_clean;
        pn_next = 0;
    }
}
static void pn_cancel(void)                   /* a load still waiting: dropped (a take, a clear go first) */
{
    uint32_t f;
    pn_adopt();
    f = plat_lock();
    ptn_swap = 0;
    plat_unlock(f);
    pn_next = 0;
}
static int pn_request(int32_t slot)           /* slot's pattern in (stopped: at once; playing: at the loop's end): 1
                                               * asked; 0 not there (its state noted) */
{
    uint32_t f;
    int st;
    pn_cancel();                              /* (pat_next is the main loop's again: the audio leaves it) */
    st = pn_decode(pn_bank_read(slot / (int32_t)EASEL_PB_PER_BANK), slot, &pat_next, &pat_next_cfg);
    pn_note(slot, st, &pat_next);
    if (st != PS_OK)
        return 0;
    pn_next = slot + 1;
    pn_next_clean = easel_pb_crc(&pat_next, &pat_next_cfg, ptn_buf);
    f = plat_lock();
    ptn_swap = 1;
    plat_unlock(f);
    return 1;
}
static int pn_write(int32_t slot)             /* the pattern in use into slot (it is that slot's now): 0 ok; -2 the bank
                                               * unreadable; -3 no note to keep; -9 busy; else the store's error */
{
    int32_t b = slot / (int32_t)EASEL_PB_PER_BANK;
    uint8_t *bk;
    easel_pat_cfg_t c;
    if (!pat.n)
        return pn_last_rc = -3;
    if (ptn_busy())
        return pn_last_rc = -9;
    if (!(bk = pn_bank_read(b)))
        return pn_last_rc = -2;
    pn_cfg_now(&c);
    easel_pb_put(bk, (uint32_t)slot % EASEL_PB_PER_BANK, &pat, &c);
    pn_writes++;
    pn_last_rc = app_store_save(OBJ_PBANK0 + (uint32_t)b, bk, EASEL_PB_BANK_BYTES);
    if (pn_last_rc)
        return pn_last_rc;
    pn_bank_st[b] = 1;
    pn_note(slot, PS_OK, &pat);
    pn_cur = slot + 1;
    pn_clean = pn_crc_now();
    return 0;
}
static int pn_delete(int32_t slot)            /* slot empty (the pattern in use, if it was that slot's, stays: not
                                               * stored now, SAVE puts it back): 0 ok; -1 nothing there; else pn_write's */
{
    int32_t b = slot / (int32_t)EASEL_PB_PER_BANK;
    uint8_t *bk;
    if (pn_st[slot] != PS_OK)
        return pn_last_rc = -1;
    if (ptn_busy())
        return pn_last_rc = -9;
    if (!(bk = pn_bank_read(b)))
        return pn_last_rc = -2;
    easel_pb_clear(bk, (uint32_t)slot % EASEL_PB_PER_BANK);
    pn_writes++;
    pn_last_rc = app_store_save(OBJ_PBANK0 + (uint32_t)b, bk, EASEL_PB_BANK_BYTES);
    if (pn_last_rc)
        return pn_last_rc;
    pn_bank_st[b] = 1;
    pn_note(slot, PS_EMPTY, &pat);
    return 0;
}
static int32_t pn_links(int32_t slot)         /* the user presets stored with slot as their pattern */
{
    int32_t b, s, n = 0;
    for (b = 0; b < USER_BANKS; b++) {
        uint8_t *bk = pr_bank_read(b);
        for (s = 0; bk && s < (int32_t)EASEL_PR_PER_BANK && b * (int32_t)EASEL_PR_PER_BANK + s < USER_N; s++)
            if (easel_pr_decode(easel_pr_bank_rec(bk, (uint32_t)s), &pr_b) == EASEL_PR_OK && pr_b.nparams > PRM_PLINK &&
                pr_b.p[PRM_PLINK] == slot + 1)
                n++;
    }
    return n;
}

void app_init(void)
{
    settings_load();
    pr_boot();                               /* the presets: the state at the last SAVE, before the engine starts */
    pn_scan();                               /* the pattern bank's slots */
    ptn_load();                              /* the pattern (stopped), and its slot */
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
    easel_random_init(&rnd, pr_seed);         /* (RND_SEED, or the restored preset's) */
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
    uint8_t save_down, save_long;        /* SAVE held; its hold went to SAVE AS */
    uint32_t save_t;                     /* when it went down */
    uint8_t play_down, play_long;        /* PLAY held (its short press: the pattern); its hold went to the drone */
    uint8_t rec_down, rec_long;          /* REC held (short: a take); its hold went to the clear's question */
    uint32_t play_at, rec_at;            /* when they went down */
    uint32_t led_mask;                   /* the buttons lit, as last handed to plat_leds */
    uint32_t enc_acts[NE];               /* the hands' events on each encoder (acts: all of them) */
    uint32_t act_at, acts;               /* the player's hands: the last key, pressure, button or encoder, and how many
                                          * (MIDI in is not the hands: VOLTAGE ART waits for these) */
} ui;
#ifdef PLAT_HOST
static uint32_t host_act_skew;               /* (act_skew: the device's clock ticking during input(), on the host) */
#define HOST_ACT_SKEW + host_act_skew
#else
#define HOST_ACT_SKEW
#endif
static uint8_t ba_on;                         /* BOOT ART up (ba_*, the screen's) */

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

/* The pages: K1..K4's names and values as shown and spoken, page by page */
enum { PAGE_OSC, PAGE_ENV, PAGE_MIX, PAGE_PULSE, PAGE_ROUTE, PAGE_SEQ, PAGE_STAGES, PAGE_RVB, PAGE_MODOSC, PAGE_MODDST,
       PAGE_PATCH, PAGE_PERF, PAGE_CLOCK, PAGE_HOME, PAGE_PRESET, PAGE_STORE, PAGE_MACRO, PAGE_EXPER, PAGE_SETUP,
       PAGE_PATTERN, PAGE_RPATCH, PAGE_MCLK, PAGES };   /* (the numbers kept: the tests and the speech name them) */
static const char *const PAGE_NAME[PAGES] = {"OSC", "ENV", "MIX", "PULSER", "UNCERTAINTY", "SEQ", "STAGES", "REVERB", "MODOSC",
                                             "MODDST", "PATCH", "PERF", "CLOCK", "HOME", "PRESETS", "SAVE AS", "MACROS",
                                             "EXPERIMENT", "SETUP", "PATTERN", "RANDOM PATCH", "CLOCK"};
static const char *const MOD_NAME[PAGES][4] = {{"RATIO", "PM", "TIMBRE", "AM"}, {"ATTACK", "SUSTAIN", "DECAY", "LPG 1"},
                                               {"LEVEL 1", "LEVEL 2", "LPG 2", "SRC 2"},
                                               {"MODE", "PERIOD", "EXT", "ENV TRIG"},
                                               {"TRIGGER", "PITCH", "TIMBRE", "SRC 1"},
                                               {"ADVANCE", "LENGTH", "PITCH", "TIMBRE"},
                                               {"STAGE", "VALUE", "PULSE", "NOW"},
                                               {"REVERB", "DECAY", "DAMPING", "SPRING"},
                                               {"MOD WAVE", "MODE", "FREQ", "FINE"},
                                               {"PITCH", "TIMBRE MOD", "PW", "WAVE"},
                                               {"SOURCE", "DEST", "DEPTH", "STATE"},
                                               {"PORTA", "GLIDE", "PRESSURE", "SEQ"},   /* (SEQ: its pitch QUANT / CONT) */
                                               {"MODE", "SYNC", "DIVISION", "TEMPO"},
                                               {"TIMBRE", "MOTION", "RANDOM", "SPACE"},
                                               {"BANK", "NUMBER", "REVERT", "STATE"},
                                               {"TO", "CURSOR", "LETTER", "WRITE"},
                                               {"MACRO", "SLOT", "TARGET", "DEPTH"},
                                               {"SNAPSHOT", "AMOUNT", "MUTATE", "FREEZE"},
                                               {"VOLT ART", "PREVIEW", "RECALL", "SETTING"},
                                               {"MODE", "LENGTH", "DIVISION", "TEMPO"},
                                               {"GENERATE", "INTENSITY", "MUTATE", "EVOLVE"},
                                               {"SOURCE", "TEMPO", "PATTERN", "PULSER"}};
/* the MODOSC / MODDST pages' K1..K4: rows of OSC_PARAM (-1: K4 of MODDST is the main wave, as PRESET) */
static const int8_t PAGE_PARAM[2][4] = {{P_MOD_WAVE, P_MOD_MODE, P_MOD_NOTE, P_MOD_FINE}, {P_PITCH_MOD, P_TIM_MOD, P_PW, -1}};
/* THE CONTROLS (v1.0, task 02): SELECT the pages, ALGORITHM the page's structure (a mode, a wave, an item), PRESET the
 * sounds, K1..K4 the shaping. A page's own functions keep their numbers above (MOD_NAME, knob_*: "the page's knob kk");
 * where one of them moved to ALGO, the knobs after it moved left by one and the last column has no knob: it is a window
 * on what ALGO sets there (KM_ALGO), or on a value only shown (KM_SHOW: STAGES' NOW). No duplicates: a function is on one
 * control. A page not listed: K1..K4 as they were, ALGO as the module's (algo_turn) */
#define KM_ALGO (-1)
#define KM_SHOW (-2)
#define KM_PPER (-3)                           /* (task 07) STAGES' K3: the PULSER page's PERIOD, the same knob */
#define KM_PMODE (-4)                          /* STAGES' K4: the PULSER page's MODE (its ALGO there) */
static const struct { uint8_t page; int8_t algo, k[4]; } KMAP[] = {
    {PAGE_MODOSC, 0, {1, 2, 3, KM_ALGO}},     /* ALGO MOD WAVE;  MODE, FREQ, FINE */
    {PAGE_MODDST, 3, {0, 1, 2, KM_ALGO}},     /* ALGO the main wave (as MAIN's);  PITCH, TIMBRE MOD, PW */
    {PAGE_PULSE, 0, {1, 2, 3, KM_ALGO}},      /* ALGO MODE;  PERIOD, EXT, ENV TRIG */
    {PAGE_ROUTE, 0, {1, 2, 3, KM_ALGO}},      /* ALGO TRIGGER (the random source's);  PITCH, TIMBRE, SRC 1 */
    {PAGE_SEQ, 0, {1, 2, 3, KM_ALGO}},        /* ALGO ADVANCE;  LENGTH, PITCH, TIMBRE */
    {PAGE_STAGES, 0, {1, 2, KM_PPER, KM_PMODE}},   /* ALGO STAGE;  VALUE, PULSE; the PULSER's PERIOD and MODE (task 07) */
    {PAGE_CLOCK, 0, {1, 2, 3, KM_ALGO}},      /* ALGO MODE (the arpeggiator's);  SYNC, DIVISION, TEMPO */
    {PAGE_MCLK, 0, {1, 2, 3, KM_ALGO}},       /* ALGO SOURCE;  TEMPO, PATTERN's sync, PULSER's sync (task 07) */
    {PAGE_MACRO, 0, {1, 2, 3, KM_ALGO}},      /* ALGO MACRO;  SLOT, TARGET, DEPTH */
};
static int km_find(uint32_t pg)               /* its row in KMAP, -1: none */
{
    uint32_t i;
    for (i = 0; i < sizeof KMAP / sizeof KMAP[0]; i++)
        if (KMAP[i].page == pg)
            return (int)i;
    return -1;
}
/* THE PANEL (phase 1 of the UX redesign; v1.0 task 02): a button a module, the module's pages on SELECT, the page's
 * structural control on ALGO (KMAP), presets on PRESET from anywhere.
 *   HOME  PERFORMANCE (the four macros), always; SELECT: MACROS (their targets; ALGO the macro), EXPERIMENT. SAVE AS
 *         (outside the round): SAVE held, or SAVE on a protected preset edited. (The PRESETS page is gone: PRESET
 *         browses, ALGO over its overlay jumps by category, REVERT is in the edits' warning)
 *   SEL   the oscillators: MAIN, MOD OSC (ALGO its wave), MOD DEST; ALGO the main wave (round) on MAIN and MOD DEST
 *   ENV   the envelope; ALGO its mode (SUSTAINED / TRANSIENT)
 *   LFO   the pulser (ALGO its mode), UNCERTAINTY (ALGO its trigger); LFO again: the pulser's manual trigger
 *   EDIT  the modulation matrix: SELECT, the manual patch field (ALGO the slot) or RANDOM PATCH (ALGO the profile),
 *         the same cables
 *   GLO   the mixer (DUAL LPG), KEYBOARD (portamento, glide, pressure, the sequencer's pitch), SETTINGS (VOLTAGE ART)
 *   ARP   the arpeggiator and the clock; ALGO the arpeggiator's mode
 *   SEQ   the five-stage sequencer: STEPS (ALGO the advance), STAGES (ALGO the stage); the pattern sequencer: PATTERN
 *         (ALGO: a STEP take's rest / back); SEQ again: a manual step of the five-stage one; HOME held + SEQ: back to
 *         stage 1
 *   FX    the spring reverb
 * A module's button opens it at the page it was last on (HOME: PERFORMANCE), never anywhere else; its button stays lit
 * while it is shown. ALGO where the module has no second control: says so. The module numbers are the ones before
 * (M_MIX is now the mixer and the global pages, M_PERF the arpeggiator). */
enum { M_OSC, M_ENV, M_MIX, M_PULSE, M_SEQ, M_RVB, M_PERF, M_PATCH, M_HOME, MODULES };
static const char *const MODULE_NAME[MODULES] = {"COMPLEX OSC", "ENVELOPE GEN", "MIX / GLOBAL", "PULSER / RANDOM",
                                                 "SEQUENCER", "SPRING REVERB", "ARPEGGIATOR", "MODULATION PATCH", "HOME"};
static const uint8_t MODULE_PAGES[MODULES][5] = {{PAGE_OSC, PAGE_MODOSC, PAGE_MODDST}, {PAGE_ENV},
                                                 {PAGE_MIX, PAGE_PERF, PAGE_SETUP}, {PAGE_PULSE, PAGE_ROUTE},
                                                 {PAGE_SEQ, PAGE_STAGES, PAGE_PATTERN}, {PAGE_RVB}, {PAGE_CLOCK, PAGE_MCLK},
                                                 {PAGE_PATCH, PAGE_RPATCH}, {PAGE_HOME, PAGE_MACRO, PAGE_EXPER, PAGE_STORE}};
static const uint8_t MODULE_NPAGES[MODULES] = {3, 1, 3, 2, 3, 1, 2, 2, 4};
static const uint8_t MODULE_RING[MODULES] = {3, 1, 3, 2, 3, 1, 2, 2, 3};   /* the pages SELECT goes round (not SAVE AS) */
static const uint8_t MODULE_BUTTON[MODULES] = {B_SEL, B_ENV, B_GLO, B_LFO, B_SEQ, B_FX, B_ARP, B_EDIT, B_HOME};
static uint8_t mod_last[MODULES] = {PAGE_OSC, PAGE_ENV, PAGE_MIX, PAGE_PULSE, PAGE_SEQ, PAGE_RVB, PAGE_CLOCK, PAGE_PATCH,
                                    PAGE_HOME};   /* the page each module was last on */
static const char *const TAB_NAME[PAGES] = {"MAIN", "ENVELOPE", "LEVELS", "PULSER", "UNCERTAINTY", "STEPS", "STAGES",
                                            "SPRINGS", "MOD OSC", "MOD DEST", "SLOT", "KEYBOARD", "ARPEGGIATOR",
                                            "PERFORMANCE", "PRESETS", "SAVE AS", "MACROS", "EXPERIMENT", "SETTINGS",
                                            "PATTERN", "RANDOM PATCH", "CLOCK"};
static uint32_t module_of(uint32_t pg)
{
    uint32_t m, i;
    for (m = 0; m < MODULES; m++)
        for (i = 0; i < MODULE_NPAGES[m]; i++)
            if (MODULE_PAGES[m][i] == pg)
                return m;
    return M_OSC;
}
static uint32_t page_index(uint32_t pg)       /* its place in its module */
{
    uint32_t m = module_of(pg), i;
    for (i = 0; i < MODULE_NPAGES[m]; i++)
        if (MODULE_PAGES[m][i] == pg)
            return i;
    return 0;
}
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
    case U_CENT: if (v > 0) text_cat(b, "+"); int_text(v, t); text_cat(b, t); text_cat(b, " CT"); break;
    case U_PCT:  int_text(v, t); text_cat(b, t); text_cat(b, "%"); break;
    default:                                                 /* octaves x 100 */
        int_text(v / 100, t); text_cat(b, t); text_cat(b, ".");
        t[0] = (char)('0' + v % 100 / 10); t[1] = (char)('0' + v % 10); t[2] = 0;
        text_cat(b, t); text_cat(b, " OCT");
        break;
    }
}
static volatile uint8_t page = PAGE_HOME;   /* main loop only; at boot the performance screen (no splash) */
static int is_mod_enc(uint32_t k) { return k >= (uint32_t)EN_K1 && k <= (uint32_t)EN_K4; }
static const char *ps_knob_name(uint32_t kk);
static const char *knob_name(uint32_t k)
{
    return page == PAGE_STORE ? ps_knob_name(k - (uint32_t)EN_K1) : MOD_NAME[page][k - (uint32_t)EN_K1];
}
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
/* HOME's pages (SELECT: PERFORMANCE, MACROS, EXPERIMENT; SAVE AS outside the round; the preset's band over all four):
 *   PERFORMANCE  K1..K4 the macros' positions; each shows its first target's real value (unit and all)
 *   SAVE AS      (task 08) SAVE held: the preset's (anywhere but PATTERN) or the pattern's (on PATTERN); ALGO the action,
 *                SAVE does it. The preset's: SAVE AS (K1 TO a user slot, K2 CURSOR, K3 LETTER: the name, K4 PATTERN:
 *                the preset's pattern, NONE or P01..P64), RENAME (K1 a user preset, K2 K3 its name: only the name
 *                written), DELETE (K1 a user preset). The pattern's: SAVE TO (K1 a slot), DELETE (K1 a pattern). Another
 *                preset or pattern in the slot written, or a DELETE: the first SAVE asks, a second within 3 s does it
 *   MACROS       ALGO the macro; K1 SLOT (its four targets), K2 TARGET (NONE or a parameter), K3 DEPTH -100..+100 %
 * SAVE elsewhere: the settings as before, and a user preset in place; INIT or a factory one (protected) edited: to SAVE
 * AS; not edited: the state only (the preset comes back at power-on). Every SAVE keeps the state (OBJ_PSTATE). */
static void fixed_text(int32_t v, int32_t w, char *b);
static void text_set(char *d, const char *s);
static int32_t pp_kind, pp_num;               /* the preset last loaded by PRESET (or ALGO over its overlay) */
/* EDITS NOT SAVED: a preset's load (PRESET from anywhere, or ALGO's category jump over PRESET's overlay) asks for a
 * deliberate second gesture. The first turn only shows the warning (ARMED), and every turn of PRESET or ALGO while
 * either keeps moving is taken by it (a fast spin, or a hand going from one to the other, is one gesture, never a
 * confirmation, whatever its detents or direction). Both left still PG_STILL_MS, the warning is READY and says what
 * each does: PRESET discards the edits and loads (the next or previous); ALGO, if PRESET raised it, discards them and
 * loads the preset in use as stored (REVERT), if ALGO raised it, jumps to the category. Any other control cancels it
 * (and does what it does); PG_WAIT_MS after the last movement it goes by itself. Nothing loaded, nothing lost, then */
static void scr_again(void);                  /* (the screen: every region again at the next frame) */
#define PG_STILL_MS 400u
#define PG_WAIT_MS 3000u
#define PG_ENCS (1u << EN_PRESET | 1u << EN_ALGO)   /* the encoders of the gesture */
enum { PG_IDLE, PG_ARMED, PG_READY };
static uint8_t pg_state, pg_from;             /* pg_from: the encoder that raised it (EN_PRESET, EN_ALGO) */
static uint32_t pg_last, pg_mark;             /* the last movement; the other controls' events then */

static uint32_t acts_other(uint32_t src)      /* the hands' events on everything but the encoders in src (bits EN_*) */
{
    uint32_t k, n = ui.acts;
    for (k = 0; k < NE; k++)
        if (src >> k & 1u)
            n -= ui.enc_acts[k];
    return n;
}

static void pr_guard_frame(uint32_t now)      /* each frame: READY after the stillness; cancelled; gone */
{
    if (pg_state == PG_IDLE)
        return;
    if (acts_other(PG_ENCS) != pg_mark || !pr_mod) {   /* another control (it has acted already), or nothing to keep */
        pg_state = PG_IDLE;
        scr_again();
    } else if (now - pg_last >= PG_WAIT_MS) {
        pg_state = PG_IDLE;
        scr_again();
    } else if (pg_state == PG_ARMED && now - pg_last >= PG_STILL_MS)
        pg_state = PG_READY;
}

/* PRESET's overlay: a preset loaded by PRESET, shown big over the page (its name, bank, number, its category, its
 * place in the round) for PO_MS after the last load; PRESET turned again: the next, ALGO: the next category's first
 * (the previous: back to the start of this one), the overlay kept. Any other control closes it and does what it does
 * on the page (the page never left: `page` is not changed). Nothing drawn in the audio interrupt; nothing written */
#define PO_MS 1500u
static uint8_t po_on;
static uint32_t po_until, po_mark;
enum { POL_NONE, POL_IN, POL_NEXT, POL_KEPT, POL_EMPTY };   /* (task 08) what PATTERN RECALL did with a preset's load:
                                               * nothing (no pattern, or SOUND ONLY), in (or in already), in at the loop's
                                               * end, kept (the pattern in use not saved, or a take), its slot empty */
static uint8_t po_link_st;
static void pn_follow(void);
static int32_t ps_to, ps_cur;                 /* SAVE AS: the slot written, the name's letter edited */
enum { PSC_PRESET, PSC_PATTERN };             /* (task 08) SAVE AS: the preset's page or the pattern's */
enum { PSA_SAVE, PSA_RENAME, PSA_DELETE };    /* its action (ALGO): the pattern's: SAVE (TO) and DELETE */
static uint8_t ps_ctx, ps_act, ps_opened;
static int32_t ps_links;                      /* DELETE (a pattern) asked: the user presets stored with it */
static char ps_name[EASEL_PR_NAME];
static uint32_t ps_confirm;                   /* until then a second write overwrites */
static int32_t pm_mac, pm_slot;               /* MACROS: the macro and target edited */
static const char PS_CHARS[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-+./#&";
#define PS_NCHARS ((int32_t)sizeof PS_CHARS - 1)

static void prm_text(int32_t i, char *b)      /* parameter i's value as the engine has it, in its unit */
{
    int32_t v = *PRM_T[i].v;
    char t[12];
    b[0] = 0;
    switch (PRM_T[i].unit) {
    case PU_PCT:    int_text(v, b); text_cat(b, "%"); break;
    case PU_TIME:   time_text(env_ms(v), b); break;
    case PU_PERIOD: time_text(PERIOD_MS[clamp(v, 0, PERIOD_N - 1)], b); break;
    case PU_GLIDE:  time_text(GLIDE_MS[clamp(v, 0, GLIDE_N - 1)], b); break;
    case PU_RVB:    time_text(RVB_MS[clamp(v, 0, RVB_N - 1)], b); break;
    case PU_ST:     int_text(v, b); text_cat(b, " ST"); break;
    case PU_RATIO:  fixed_text(MOD_RATIO_X1000[clamp(v, 0, MOD_RATIO_N - 1)], 1000, b); break;
    case PU_PM:     fixed_text(v * 5, 100, b); break;
    case PU_OSC:    param_text(PRM_T[i].arg, b); break;
    default:        int_text(v, t); text_cat(b, t); break;
    }
}

static int pp_state(int32_t kind, int32_t num)   /* a slot: PS_OK, PS_EMPTY, PS_BAD */
{
    if (kind == PK_INIT)
        return PS_OK;
    if (kind == PK_FACT)
        return fact_name(num) ? PS_OK : PS_EMPTY;
    return num >= 0 && num < USER_N ? pr_ust[num] : PS_EMPTY;
}

static int32_t ps_find(int pat, int st, int32_t from, int32_t dir)   /* from `from` on in dir, the first slot in state
                                                                     * st (the user presets' or the patterns'), -1 */
{
    int32_t i;
    for (i = from; i >= 0 && i < USER_N; i += dir)
        if ((pat ? pn_st[i] : pr_ust[i]) == st)
            return i;
    return -1;
}

static void pn_slot_name(int32_t u, char *b)  /* P01 .. P64 */
{
    b[0] = 'P';
    b[1] = (char)('0' + (u + 1) / 10);
    b[2] = (char)('0' + (u + 1) % 10);
    b[3] = 0;
}

static void ps_slot_text(int32_t u, char *b)  /* a slot and what it holds: U05 NAME, P05 16 ST 23 N, ... EMPTY / DAMAGED */
{
    char n[12];
    int st = ps_ctx == PSC_PATTERN ? pn_st[u] : pr_ust[u];
    if (ps_ctx == PSC_PATTERN)
        pn_slot_name(u, b);
    else {
        text_set(b, "U");
        int_text(u + 1, n);
        text_cat(b, n);
    }
    text_cat(b, " ");
    if (st == PS_BAD)
        text_cat(b, "DAMAGED");
    else if (st != PS_OK)
        text_cat(b, "EMPTY");
    else if (ps_ctx == PSC_PATTERN) {
        int_text(pn_steps[u], n);
        text_cat(b, n);
        text_cat(b, " ST ");
        int_text(pn_notes[u], n);
        text_cat(b, n);
        text_cat(b, " N");
    } else
        text_cat(b, pr_uname[u]);
}

static const char *ps_act_name(void)
{
    if (ps_ctx == PSC_PATTERN)
        return ps_act == PSA_DELETE ? "DELETE" : "SAVE TO";
    return ps_act == PSA_RENAME ? "RENAME" : ps_act == PSA_DELETE ? "DELETE" : "SAVE AS";
}

static void ps_begin(int ctx)                 /* SAVE AS: its first action, SAVE: the preset's slot (this user preset's,
                                               * or the first empty) and name; the pattern's slot (its own, or the
                                               * first empty) */
{
    int32_t u;
    ps_ctx = (uint8_t)ctx;
    ps_act = PSA_SAVE;
    ps_cur = 0;
    ps_confirm = 0;
    if (ctx == PSC_PATTERN) {
        u = ps_find(1, PS_EMPTY, 0, 1);
        ps_to = pn_cur ? pn_cur - 1 : u >= 0 ? u : 0;
        return;
    }
    ps_to = pr_kind == PK_USER ? pr_num : 0;
    if (pr_kind != PK_USER)
        for (u = USER_N - 1; u >= 0; u--)
            if (pr_ust[u] == PS_EMPTY)
                ps_to = u;
    pr_name_set(ps_name, pr_name);
}

static void scr_again(void);
static void ps_open(int ctx)                  /* SAVE AS's page, from the start */
{
    page = PAGE_STORE;
    ps_begin(ctx);
    ps_opened = 1;
    scr_again();
}

static void ps_set_act(int32_t e)             /* ALGO on SAVE AS: the next action (round); its slot: the one in use's,
                                               * or the first that holds one */
{
    int32_t n = ps_ctx == PSC_PATTERN ? 2 : 3, i = ps_ctx == PSC_PATTERN ? ps_act == PSA_DELETE : ps_act, u;
    char t[32];
    i = ((i + e % n) % n + n) % n;
    if (ps_ctx == PSC_PATTERN) {
        ps_act = i ? PSA_DELETE : PSA_SAVE;
        ps_confirm = 0;
        if (ps_act == PSA_SAVE)
            ps_begin(PSC_PATTERN);
        else
            ps_to = pn_cur && pn_st[pn_cur - 1] == PS_OK ? pn_cur - 1 : (u = ps_find(1, PS_OK, 0, 1)) >= 0 ? u : 0;
    } else if (i == PSA_SAVE)
        ps_begin(PSC_PRESET);
    else {
        ps_act = (uint8_t)i;
        ps_confirm = 0;
        ps_cur = 0;
        ps_to = pr_kind == PK_USER && pr_ust[pr_num] == PS_OK ? pr_num : (u = ps_find(0, PS_OK, 0, 1)) >= 0 ? u : 0;
        pr_name_set(ps_name, pr_ust[ps_to] == PS_OK ? pr_uname[ps_to] : "");
    }
    scr_again();                              /* (the knobs' names: this action's) */
    ps_slot_text(ps_to, t);
    app_say(ps_act_name(), t);
}

static int ptn_busy(void);
static void ps_write_pattern(uint32_t now, int armed)   /* SAVE on SAVE AS, the pattern's */
{
    int rc;
    char n[8];
    pn_slot_name(ps_to, n);
    if (ps_act == PSA_DELETE) {
        if (pn_st[ps_to] != PS_OK) {
            app_say("DELETE", "EMPTY SLOT");
            return;
        }
        if (!armed) {                         /* asked first, with the presets stored with it */
            char t[16];
            ps_links = pn_links(ps_to);
            ps_confirm = now + 3000u;
            text_set(t, "DELETE ");
            text_cat(t, n);
            text_cat(t, "?");
            app_say(t, ps_links ? "LINKED: SAVE AGAIN" : "SAVE AGAIN");
            return;
        }
        ps_confirm = 0;
        rc = pn_delete(ps_to);
        app_say(rc == 0 ? "DELETED" : rc == -2 ? "BANK DAMAGED" : "DELETE FAILED", n);
        return;
    }
    if (!pat.n) {
        app_say("SAVE TO", "PATTERN EMPTY");
        return;
    }
    if (pn_st[ps_to] == PS_OK && ps_to + 1 != pn_cur && !armed) {   /* another pattern there: ask first */
        ps_confirm = now + 3000u;
        app_say("OVERWRITE?", "SAVE AGAIN");
        return;
    }
    ps_confirm = 0;
    rc = pn_write(ps_to);
    if (rc == 0 && ptn_save() != 0)           /* (the pattern in use's slot, kept for the next power-on) */
        rc = ptn_wrote;
    app_say(rc == 0 ? "SAVED" : rc == -2 ? "BANK DAMAGED" : "SAVE FAILED", rc == 0 ? n : "NOT WRITTEN");
}

static void ps_write(void)                    /* SAVE on SAVE AS: its action */
{
    uint32_t now = plat_ms();
    int rc, armed = (int32_t)(ps_confirm - now) > 0;
    char n[24], t[16];
    if (ptn_busy()) {                         /* nothing written to the flash while the pattern plays or records */
        app_say(ps_act_name(), "STOP THE PATTERN");
        return;
    }
    if (ps_ctx == PSC_PATTERN) {
        ps_write_pattern(now, armed);
        return;
    }
    if (ps_act == PSA_RENAME) {               /* the name alone, no question (nothing lost) */
        if (!ps_name[0])
            pr_name_set(ps_name, "USER");
        rc = pr_user_rename(ps_to, ps_name);
        if (rc == 0)
            pr_state_save();                  /* (the preset in use renamed: its state) */
        ps_slot_text(ps_to, n);
        app_say(rc == 0 ? "RENAMED" : rc == -1 ? "RENAME" : rc == -2 ? "BANK DAMAGED" : "SAVE FAILED",
                rc == 0 ? n : rc == -1 ? "EMPTY SLOT" : "NOT WRITTEN");
        return;
    }
    if (ps_act == PSA_DELETE) {
        if (pr_ust[ps_to] != PS_OK) {
            app_say("DELETE", "EMPTY SLOT");
            return;
        }
        ps_slot_text(ps_to, n);
        if (!armed) {
            ps_confirm = now + 3000u;
            text_set(t, "DELETE U");
            int_text(ps_to + 1, t + 8);
            text_cat(t, "?");
            app_say(t, "SAVE AGAIN");
            return;
        }
        ps_confirm = 0;
        rc = pr_user_delete(ps_to);
        app_say(rc == 0 ? "DELETED" : rc == -2 ? "BANK DAMAGED" : "DELETE FAILED", rc == 0 ? n : "NOT WRITTEN");
        return;
    }
    if (pr_ust[ps_to] == PS_OK && !(pr_kind == PK_USER && pr_num == ps_to) && !armed) {
        ps_confirm = now + 3000u;             /* another preset there: ask first (a damaged slot holds none) */
        app_say("OVERWRITE?", "SAVE AGAIN");
        return;
    }
    ps_confirm = 0;
    if (!ps_name[0])
        pr_name_set(ps_name, "USER");
    rc = pr_user_write(ps_to, ps_name);
    if (rc == 0)
        pr_state_save();
    text_set(n, "U");
    int_text(ps_to + 1, t);
    text_cat(n, t);
    text_cat(n, " ");
    text_cat(n, pr_name);
    app_say(rc == 0 ? "SAVED" : rc == -2 ? "BANK DAMAGED" : "SAVE FAILED", rc == 0 ? n : "NOT WRITTEN");
}

/* SAVE's pattern (task 08): its slot, in place, if it is edited (or its slot was deleted: back); on PATTERN, a NEW
 * pattern into the first empty slot. 0 nothing to do; 1 + the slot written; PN_FULL the bank full (on PATTERN: SAVE AS's
 * pattern page, to choose); else pn_write's error */
#define PN_FULL (-100)
static int pn_save_short(void)
{
    int32_t u;
    int rc;
    if (!pat.n)
        return 0;
    if (pn_cur && pn_edited())
        u = pn_cur - 1;
    else if (!pn_cur && page == PAGE_PATTERN) {
        if ((u = ps_find(1, PS_EMPTY, 0, 1)) < 0)
            return PN_FULL;
    } else
        return 0;
    rc = pn_write(u);
    return rc == 0 ? u + 1 : rc;
}

static void pr_save_button(void)              /* SAVE (the settings already written, if they changed): what has a place
                                               * and changed, in place, in this order: the pattern's slot, the user
                                               * preset in use, the state (the next power-on's), the pattern in use */
{
    int rc = 0, pw;
    char a[24], n[8];
    if (page == PAGE_SETUP) {                 /* SETUP: the settings only (not the preset); the state too if PATTERN
                                               * RECALL changed (it keeps it) */
        if (pr_follow != pst_follow)
            rc = pr_state_save();
        app_say(rc == 0 ? "SAVED" : "SAVE FAILED", "SETTINGS");
        return;
    }
    if (page == PAGE_STORE) {
        ps_write();
        return;
    }
    pw = pn_save_short();
    if (pw == PN_FULL) {                      /* a NEW pattern, the bank full: SAVE AS's pattern page (nothing written) */
        ps_open(PSC_PATTERN);
        app_say("PATTERN BANK FULL", "SAVE TO");
        return;
    }
    text_set(a, "SAVED");
    if (pw > 0) {                             /* (the pattern's slot written: said with the rest) */
        pn_slot_name(pw - 1, n);
        text_cat(a, " + ");
        text_cat(a, n);
    }
    if (pr_kind == PK_USER && pr_ust[pr_num] != PS_BAD) {   /* a user preset: in place, if it changed (or was deleted) */
        if (pr_mod)
            rc = pr_user_write(pr_num, pr_name);
        if (rc == 0)
            rc = pr_state_save();
        app_say(rc == 0 ? a : rc == -2 ? "BANK DAMAGED" : "SAVE FAILED", rc == 0 ? pr_name : "NOT WRITTEN");
    } else if (pr_mod || pr_kind == PK_USER) {   /* INIT or a factory preset, edited (or a damaged slot's): SAVE AS */
        ps_open(PSC_PRESET);
        app_say(pr_kind == PK_USER ? "DAMAGED" : "PROTECTED", "SAVE AS");
    } else {
        rc = pr_state_save();                 /* not edited: which preset, for the next power-on (if it changed) */
        app_say(rc == 0 ? a : "SAVE FAILED", pr_name);
    }
    if (pw < 0)
        app_say("PATTERN", pw == -2 ? "BANK DAMAGED" : "NOT SAVED");
    else if (ptn_save() != 0)                 /* the pattern in use, if it changed */
        app_say("PATTERN", "NOT SAVED");
}

static int32_t pm_target_index(int32_t t)     /* MACROS' list of targets: NONE, then every macro's parameter */
{
    int32_t i, n = 0;
    for (i = 0; i < PRM_N; i++)
        if (PRM_T[i].name && ++n && t == i + 1)
            return n;
    return 0;
}
static int32_t pm_target_at(int32_t n)        /* the list's nth: 0 NONE, else a parameter's number + 1 */
{
    int32_t i, c = 0;
    for (i = 0; i < PRM_N && n > 0; i++)
        if (PRM_T[i].name && ++c == n)
            return i + 1;
    return 0;
}
static int32_t pm_targets(void)               /* the list's length, NONE included */
{
    int32_t i, n = 1;
    for (i = 0; i < PRM_N; i++)
        n += PRM_T[i].name != 0;
    return n;
}

/* EXPERIMENT (HOME's fifth page): try things and come back.
 *   SNAPSHOT  the sound as it is, in RAM: the edit buffer as a preset (easel_preset_t, as a preset would store it: the
 *             parameters' bases, the matrix, the sequencer's stages and pulses, the macros and their positions, the
 *             wave), never the flash, never a preset. K1 up takes it; a snapshot there that differs from the sound now
 *             is replaced only by a second turn within 2.5 s.
 *   RECALL    K1 down: the snapshot back, as a preset loads (the continuous values gliding PR_RAMP frames), the preset
 *             in use and its stored form untouched (EDITED if it differs); as often as wanted. It replaces the sound
 *             now: a second turn within 2.5 s (none needed when they are the same: nothing to do).
 *   MUTATE    K3 up: a variation of the sound now (core/easel_mutate, its own generator), AMOUNT (K2) 0..100 % from a
 *             touch to a transformation; through the same glide. Never the snapshot, never the flash. With no snapshot
 *             to come back to, the first turn only warns.
 *   FREEZE    K4: ON, the Source of Uncertainty draws no new values (the four held as they are, the matrix's RND
 *             sources with them; the generator waits where it is); everything else runs (the voice, the envelope,
 *             the pulser, the sequencer, the arpeggiator, the keys). OFF: the next trigger draws the next value of the
 *             same sequence: no catch-up, no jump at the switch. Not saved (a performance switch).
 * What MUTATE may change (EX_MUT, a row a parameter of PRM_T): KEEP the tuning (the pitch modulation, random and
 * sequencer pitch depths, and every cord to PITCH), the MIDI and performance set-up (portamento, glide, pressure,
 * the sequencer's quantising, the arpeggiator, the clock), the channels' levels; CHOICE the modes and routes (only past
 * 50 %); CONT the rest, some within a safer range: the PM index up to 3 turns, the attack up to 2 s and the decay up to
 * 10 s, the sustain up to 3 s, the reverb's amount up to 70 % (a higher one set by hand is not raised). */
#define EX_F (-32768)
#define EX_T 32767
static const struct { uint8_t kind; int16_t cap_lo, cap_hi; } EX_MUT[] = {
    {EASEL_MUT_CONT, EX_F, EX_T}, {EASEL_MUT_CONT, 0, 60}, {EASEL_MUT_CONT, EX_F, EX_T}, {EASEL_MUT_CONT, EX_F, EX_T},
    {EASEL_MUT_CHOICE, EX_F, EX_T}, {EASEL_MUT_CHOICE, EX_F, EX_T}, {EASEL_MUT_CONT, EX_F, EX_T},
    {EASEL_MUT_CONT, EX_F, EX_T}, {EASEL_MUT_KEEP, 0, 0}, {EASEL_MUT_CONT, EX_F, EX_T}, {EASEL_MUT_CONT, EX_F, EX_T},
    {EASEL_MUT_CONT, 0, 19}, {EASEL_MUT_CONT, 0, 20}, {EASEL_MUT_CONT, 0, 23}, {EASEL_MUT_CHOICE, EX_F, EX_T},
    {EASEL_MUT_CHOICE, EX_F, EX_T}, {EASEL_MUT_KEEP, 0, 0}, {EASEL_MUT_KEEP, 0, 0}, {EASEL_MUT_CHOICE, EX_F, EX_T},
    {EASEL_MUT_CHOICE, EX_F, EX_T}, {EASEL_MUT_CHOICE, EX_F, EX_T}, {EASEL_MUT_CONT, EX_F, EX_T},
    {EASEL_MUT_CHOICE, EX_F, EX_T}, {EASEL_MUT_CHOICE, EX_F, EX_T}, {EASEL_MUT_CHOICE, EX_F, EX_T},
    {EASEL_MUT_KEEP, 0, 0}, {EASEL_MUT_CONT, EX_F, EX_T}, {EASEL_MUT_CHOICE, EX_F, EX_T},
    {EASEL_MUT_CHOICE, EX_F, EX_T}, {EASEL_MUT_CONT, EX_F, EX_T}, {EASEL_MUT_KEEP, 0, 0}, {EASEL_MUT_CONT, EX_F, EX_T},
    {EASEL_MUT_CONT, EX_F, EX_T}, {EASEL_MUT_CONT, EX_F, EX_T}, {EASEL_MUT_CONT, EX_F, EX_T},
    {EASEL_MUT_CONT, EX_F, EX_T}, {EASEL_MUT_CONT, EX_F, EX_T},
    {EASEL_MUT_CONT, 0, 70}, {EASEL_MUT_CONT, EX_F, EX_T}, {EASEL_MUT_CONT, EX_F, EX_T}, {EASEL_MUT_CONT, EX_F, EX_T},
    {EASEL_MUT_KEEP, 0, 0}, {EASEL_MUT_KEEP, 0, 0}, {EASEL_MUT_KEEP, 0, 0}, {EASEL_MUT_KEEP, 0, 0},
    {EASEL_MUT_KEEP, 0, 0}, {EASEL_MUT_KEEP, 0, 0}, {EASEL_MUT_KEEP, 0, 0}, {EASEL_MUT_KEEP, 0, 0},
    {EASEL_MUT_KEEP, 0, 0}, {EASEL_MUT_KEEP, 0, 0}, {EASEL_MUT_KEEP, 0, 0}, {EASEL_MUT_KEEP, 0, 0},
    {EASEL_MUT_KEEP, 0, 0},                   /* 49..53: the clock (task 07), the instrument's: never mutated */
    {EASEL_MUT_KEEP, 0, 0}, {EASEL_MUT_KEEP, 0, 0},   /* 54, 55 (task 08): the preset's pattern, PATTERN RECALL */
};
typedef char ex_mut_rows[(int32_t)(sizeof EX_MUT / sizeof EX_MUT[0]) == PRM_N ? 1 : -1];   /* (a row a parameter) */
#define EX_ARM_MS 2500u
enum { EX_ARM_NONE, EX_ARM_TAKE, EX_ARM_RECALL, EX_ARM_MUTATE };
static easel_preset_t ex_snap;                /* the snapshot (RAM only) */
static uint8_t ex_have, ex_arm, ex_from_kind;
static int32_t ex_from_num, ex_amount = 30, ex_count, ex_last;   /* where it was taken; MUTATE's amount; mutations
                                                                  * since it was taken or recalled; the last's changes */
static uint32_t ex_arm_until, ex_takes, ex_recalls;
static easel_mut_rng_t ex_rng = {0x6D757461u};   /* MUTATE's own generator ("muta"): not the sound's */

static int ex_same(void)                      /* the sound now is the snapshot (the name aside) */
{
    if (!ex_have)
        return 0;
    pr_capture(&pr_b, ex_snap.name);
    return pr_crc(&pr_b) == pr_crc(&ex_snap);
}

static int ex_armed(int what)                 /* a second turn within EX_ARM_MS of the first: do it */
{
    uint32_t now = plat_ms();
    if (ex_arm == what && (int32_t)(ex_arm_until - now) > 0) {
        ex_arm = EX_ARM_NONE;
        return 1;
    }
    ex_arm = (uint8_t)what;
    ex_arm_until = now + EX_ARM_MS;
    return 0;
}

static void ex_take(void)
{
    if (ex_have && !ex_same() && !ex_armed(EX_ARM_TAKE)) {
        app_say("REPLACE SNAPSHOT?", "TURN AGAIN");
        return;
    }
    pr_capture(&ex_snap, pr_name);
    ex_have = 1;
    ex_from_kind = pr_kind;
    ex_from_num = pr_num;
    ex_count = 0;
    ex_arm = EX_ARM_NONE;
    ex_takes++;
    app_say("SNAPSHOT", "TAKEN");
}

static void ex_recall(void)
{
    if (!ex_have) {
        app_say("SNAPSHOT", "EMPTY");
        return;
    }
    if (ex_same()) {
        app_say("SNAPSHOT", "SAME AS NOW");
        return;
    }
    if (!ex_armed(EX_ARM_RECALL)) {
        app_say("RECALL?", "TURN AGAIN");
        return;
    }
    pr_apply(&ex_snap, PA_GLIDE | PA_KEEP);  /* (the preset in use stays the one in use: EDITED if it differs) */
    rp_cancel();                              /* (RANDOM PATCH: EVOLVE stopped, the snapshot's patch as it is) */
    ex_count = 0;
    ex_recalls++;
    app_say("RECALLED", "SNAPSHOT");
}

static void ex_mutate(void)
{
    static easel_mut_param_t d[PRM_N];
    int32_t i;
    char t[24], n[12];
    if (!ex_have && !ex_armed(EX_ARM_MUTATE)) {   /* nothing to come back to: say so first */
        app_say("NO SNAPSHOT", "TURN AGAIN");
        return;
    }
    ex_arm = EX_ARM_NONE;
    for (i = 0; i < PRM_N; i++) {
        d[i].lo = (int16_t)prm_lo(i);
        d[i].hi = (int16_t)prm_hi(i);
        d[i].cap_lo = EX_MUT[i].cap_lo;
        d[i].cap_hi = EX_MUT[i].cap_hi;
        d[i].kind = EX_MUT[i].kind;
    }
    pr_capture(&pr_a, pr_name);               /* the sound now, as a preset; its variation; applied as a recall */
    ex_last = (int32_t)easel_mutate_params(pr_a.p, d, (uint32_t)PRM_N, (uint32_t)ex_amount, &ex_rng);
    ex_last += (int32_t)easel_mutate_cords(pr_a.cord, 1u << EASEL_MX_DST_PITCH, (uint32_t)ex_amount, &ex_rng);
    pr_apply(&pr_a, PA_GLIDE | PA_KEEP);
    ex_count++;
    int_text(ex_last, n);
    text_set(t, n);
    text_cat(t, ex_last == 1 ? " CHANGE" : " CHANGES");
    app_say("MUTATED", t);
}

/* RANDOM PATCH (v1.0, tasks 04, 05: EDIT's second page, the patch field's generative view): the matrix's routing made, varied and
 * evolved by chance with a character (core/easel_rpatch: its own generator, five profiles), never a parameter.
 *   ALGO      the PROFILE: ORGANIC, RHYTHMIC, CHAOTIC, DRONE, NOISE (round)
 *   K1        up: GENERATE, a new patch (the whole table); down: RESTORE, the patch before RANDOM PATCH's operations
 *             (a second turn within RP_ARM_MS, nothing else touched between: as EXPERIMENT's RECALL)
 *   K2        INTENSITY 0..100 %: how many cords, how deep, how much a MUTATE or an EVOLVE moves; 0: nothing changes
 *   K3        up: MUTATE, a part of the patch changed, the rest kept; down: CLEAR, every cord out (a second turn,
 *             as RESTORE)
 *   K4        EVOLVE: up starts it (at its rate), further up faster (RATE 1..8); down stops it at once, the patch as it
 *             is then (stopped, down: a slower rate for the next start)
 * The patch moves to what an operation made by gliding (rp_frame, the main loop): each cord's depth at the profile's
 * rate (CLEAR, RESTORE faster), a route changed by fading the old one to 0 first, a new cord from 0; the matrix fades
 * each step further (its own 10 ms): no phase, envelope, sequencer or transport reset, nothing in the audio interrupt
 * but the table it already follows. The table is the PATCH page's (its Virtual Patch Field shows it, its knobs edit it;
 * a cord edited there while EVOLVE runs is held: EVOLVE leaves it as the player set it), a preset's (SAVE keeps it
 * as any edit). RESTORE's patch: the table as it was before the first operation since the table last changed by
 * other hands (a session: GENERATE, MUTATE, EVOLVE in a row come back to before the first). EVOLVE stops at a preset's
 * load, a RECALL, a CLEAR, a RESTORE, and is off at power-on: never resumed by itself. Nothing written to the flash */
#define RP_ARM_MS 2500u
#define RP_FAST 400u                          /* CLEAR, RESTORE: % a second */
/* GENERATE's, MUTATE's glide: 150..400 % a second (the player's turn heard at once, a new patch never in less than a
 * quarter of a second); EVOLVE's own glides are the profile's (DRONE's 10 % a second, NOISE's 900) */
#define RP_OP_GLIDE 150u
#define RP_OP_GLIDE_MAX 400u
enum { RP_ARM_NONE, RP_ARM_RESTORE, RP_ARM_CLEAR };
static easel_rp_t rp;                         /* the generator and the walks: RANDOM PATCH's own */
static easel_pr_cord_t rp_tgt[EASEL_PR_CORDS];   /* where each cord is going */
static easel_pr_cord_t rp_w[EASEL_PR_CORDS];  /* the table as RANDOM PATCH last saw (or wrote) it */
static easel_pr_cord_t rp_back[EASEL_PR_CORDS];  /* RESTORE's */
static float rp_acc[EASEL_PR_CORDS];          /* each glide's fraction of a % */
static uint8_t rp_prof, rp_int = 50, rp_rate = 3, rp_evolving, rp_have_back, rp_extern = 1, rp_arm, rp_seeded;
static uint16_t rp_glide = 100;               /* % a second now */
static uint32_t rp_pin;                       /* cords the player edited while EVOLVE ran: left alone */
static uint32_t rp_next, rp_at, rp_arm_until, rp_arm_acts, rp_beat_mark, rp_beat_at;
static uint32_t rp_ops, rp_events, rp_changes, rp_steps;   /* (counted: the tests, the report) */
#ifdef PLAT_HOST
static uint32_t host_rp_seed;                 /* (rp_seed N: a fixed seed for the next operation's first) */
static uint32_t host_rp_jump, host_rp_dups;   /* (since "mark": a pair's change in a frame past the glide's step, pitch's
                                               * intervals aside; frames with a pair in two slots: task 12) */
#endif

static void rp_read(uint32_t k, easel_pr_cord_t *c)
{
    c->state = pat_state[k] < PAT_STATES ? pat_state[k] : PAT_EMPTY;
    c->src = c->state ? (uint8_t)pat_src[k] : 0;
    c->dst = c->state ? (uint8_t)pat_dst[k] : 0;
    c->depth = c->state ? (int8_t)pat_depth[k] : 0;
}
static int rp_same(const easel_pr_cord_t *a, const easel_pr_cord_t *b)
{
    return a->state == b->state && (a->state == PAT_EMPTY ||
                                    (a->src == b->src && a->dst == b->dst && a->depth == b->depth));
}
static void rp_write(uint32_t k, const easel_pr_cord_t *c)   /* one cord into the table, whole (the interrupt reads it
                                                              * at its blocks: never half a cord) */
{
    uint32_t f = plat_lock();
    pat_src[k] = (int8_t)c->src;
    pat_dst[k] = (int8_t)c->dst;
    pat_depth[k] = c->depth;
    pat_state[k] = c->state;
    plat_unlock(f);
    rp_w[k] = *c;
}

static void rp_activity(easel_rp_act_t *a)   /* which sources move now (the routes worth making) */
{
    float mh = easel_cx_mod_hz(&osc);
    int pul = pulse_mode_i != EASEL_PULSER_OFF, sq = seq_adv_i != ADV_OFF, i;
    int rn = !rnd_freeze && (rnd_trig_src == TRIG_KEYS || rnd_trig_src == TRIG_BOTH || (rnd_trig_src == TRIG_PULSE && pul) ||
                             (rnd_trig_src == TRIG_SEQ && sq));
    a->a[EASEL_MX_SRC_MODOSC] = (uint8_t)(mh <= 40.0f ? 100 : mh >= 80.0f ? 5 : (int32_t)(100.0f - (mh - 40.0f) * 2.375f));
    a->a[EASEL_MX_SRC_ENV] = 100;             /* (the keys, the pulser: there is always a note to come) */
    a->a[EASEL_MX_SRC_PULSER] = (uint8_t)(pul ? 100 : 5);
    for (i = 0; i < 4; i++)
        a->a[EASEL_MX_SRC_RND1 + i] = (uint8_t)(rn ? 100 : 10);
    a->a[EASEL_MX_SRC_SEQ] = (uint8_t)(sq ? 100 : 10);
    a->a[EASEL_MX_SRC_PRESSURE] = 50;
}

static void rp_seed_once(void)                /* the generator's seed: at the first operation (the clock then: a
                                               * different patch each session; rp_seed: a fixed one) */
{
    if (rp_seeded)
        return;
    rp_seeded = 1;
#ifdef PLAT_HOST
    if (host_rp_seed) {
        easel_rp_seed(&rp, host_rp_seed);
        return;
    }
#endif
    easel_rp_seed(&rp, plat_ms() * 2654435761u ^ ui.acts * 40503u ^ 0x52504154u);
}

static void rp_session(void)                  /* an operation begins: RESTORE's patch, unless this session's */
{
    uint32_t k;
    if (rp_extern || !rp_have_back) {
        for (k = 0; k < EASEL_PR_CORDS; k++)
            rp_read(k, &rp_back[k]);
        rp_have_back = 1;
        rp_extern = 0;
    }
    rp_seed_once();
}

static void rp_hold(void)                     /* every cord where it is now (EVOLVE stopped: the patch as it is) */
{
    uint32_t k;
    for (k = 0; k < EASEL_PR_CORDS; k++) {
        rp_read(k, &rp_tgt[k]);
        rp_w[k] = rp_tgt[k];
        rp_acc[k] = 0.0f;
    }
}

static void rp_cancel(void)                   /* the sound replaced (a preset, a RECALL): EVOLVE off, nothing gliding */
{
    rp_evolving = 0;
    rp_arm = RP_ARM_NONE;
    rp_hold();
    easel_rp_adopt(&rp, rp_tgt, ~0u);         /* (its cords' walks round their own depths: task 12) */
    rp_extern = 1;
}

static int rp_leaving(uint32_t k, uint32_t s, uint32_t d)   /* another slot still on the pair s -> d, on its way out
                                                              * of it: the matrix's lower slot holds a pair, a
                                                              * higher one adds nothing, and the one taking over fades
                                                              * at the matrix's 10 ms, not at the glide: the pair, gone
                                                              * or come at once (task 12). Waited for: out, then in */
{
    uint32_t j;
    for (j = 0; j < EASEL_PR_CORDS; j++)
        if (j != k && rp_w[j].state != PAT_EMPTY && rp_w[j].src == s && rp_w[j].dst == d &&
            (rp_tgt[j].state == PAT_EMPTY || rp_tgt[j].src != s || rp_tgt[j].dst != d))
            return 1;
    return 0;
}

static void rp_move(uint32_t k, uint32_t dt)  /* cord k a glide's step toward its target */
{
    easel_pr_cord_t w = rp_w[k];
    const easel_pr_cord_t *t = &rp_tgt[k];
    float f = (float)rp_glide * (float)dt * 0.001f + rp_acc[k];
    int32_t st = (int32_t)f, to;
    if (rp_same(&w, t)) {
        rp_acc[k] = 0.0f;
        return;
    }
    rp_acc[k] = f - (float)st;
    if (w.state == PAT_EMPTY) {               /* a new cord: from 0 */
        if (rp_leaving(k, t->src, t->dst))
            return;                           /* (its pair still sounding in another slot, going: after it) */
        w.src = t->src;
        w.dst = t->dst;
        w.state = t->state;
        w.depth = 0;
        st = 0;
    }
    to = t->state == PAT_EMPTY || w.src != t->src || w.dst != t->dst || w.state != t->state ? 0 : t->depth;
                                              /* (a route, OFF / ON: out first) */
    if (w.dst == EASEL_MX_DST_PITCH || w.state == PAT_OFF)
        st = 200;                             /* (pitch: a step, an interval, not a glide through the others; OFF:
                                               * not heard) */
    if (to != w.depth && st) {
        int32_t d = to - w.depth;
        w.depth = (int8_t)(w.depth + (d > st ? st : d < -st ? -st : d));
    }
    if (w.depth == 0 && to == 0) {            /* out: the cord gone, or its new route, its new state */
        if (t->state == PAT_EMPTY || ((w.src != t->src || w.dst != t->dst) && rp_leaving(k, t->src, t->dst))) {
            w.src = w.dst = 0;                /* (a new route another slot still leaves: this one's freed, then in) */
            w.state = PAT_EMPTY;
        } else {
            w.src = t->src;
            w.dst = t->dst;
            w.state = t->state;
        }
    }
    rp_steps++;
    rp_write(k, &w);
}

#ifdef PLAT_HOST
static uint32_t host_rp_eff(int8_t e[EASEL_MX_SRC_COUNT][EASEL_MX_DST_COUNT])   /* each pair as the matrix hears it
                                                              * (the lowest slot on it; OFF: 0); the pairs twice */
{
    uint8_t seen[EASEL_MX_SRC_COUNT][EASEL_MX_DST_COUNT];
    uint32_t k, n = 0;
    memset(seen, 0, sizeof seen);
    memset(e, 0, sizeof(int8_t) * EASEL_MX_SRC_COUNT * EASEL_MX_DST_COUNT);
    for (k = 0; k < EASEL_PR_CORDS; k++) {
        const easel_pr_cord_t *w = &rp_w[k];
        if (w->state == PAT_EMPTY || w->src >= EASEL_MX_SRC_COUNT || w->dst >= EASEL_MX_DST_COUNT)
            continue;
        if (seen[w->src][w->dst]) {
            n++;
            continue;
        }
        seen[w->src][w->dst] = 1;
        e[w->src][w->dst] = w->state == PAT_ON ? w->depth : 0;
    }
    return n;
}
#endif

static uint32_t rp_ival(void) { return easel_rp_interval(&rp, rp_prof, rp_rate); }
static uint16_t rp_op_glide(void)             /* GENERATE's, MUTATE's: the profile's, within RP_OP_GLIDE..RP_OP_GLIDE_MAX */
{
    uint32_t g = easel_rp_glide(rp_prof);
    return (uint16_t)(g < RP_OP_GLIDE ? RP_OP_GLIDE : g > RP_OP_GLIDE_MAX ? RP_OP_GLIDE_MAX : g);
}

static void rp_frame(uint32_t now)            /* main loop, each frame: other hands' edits taken, EVOLVE, the glides */
{
    uint32_t k, dt = now - rp_at;
    easel_pr_cord_t c;
    rp_at = now;
    dt = dt > 100u ? 100u : dt;
    for (k = 0; k < EASEL_PR_CORDS; k++) {    /* the table changed by others (the PATCH page, a preset, MUTATE...) */
        rp_read(k, &c);
        if (rp_same(&c, &rp_w[k]))
            continue;
        rp_w[k] = rp_tgt[k] = c;
        rp_acc[k] = 0.0f;
        easel_rp_adopt(&rp, rp_tgt, 1u << k);   /* (its walk round its depth as set) */
        rp_extern = 1;
        if (rp_evolving)
            rp_pin |= 1u << k;                /* (the player's: EVOLVE leaves it) */
    }
    if (rp_evolving) {
        int due = (int32_t)(now - rp_next) >= 0;
        if (easel_rp_on_beat(rp_prof)) {      /* RHYTHMIC: on a beat (the pulser, the sequencer, the arpeggiator), the
                                               * interval its least spacing; no beat for a while: the clock */
            uint32_t b = pulser.count + seq.steps + arp_steps;
            int beat = b != rp_beat_mark;
            if (beat) {
                rp_beat_mark = b;
                rp_beat_at = now;
            }
            due = due && (beat || now - rp_beat_at > 2000u);
        }
        if (due) {
            easel_rp_act_t a;
            rp_activity(&a);
            rp_changes += easel_rp_evolve(&rp, rp_tgt, rp_prof, rp_int, &a, rp_pin);
            rp_events++;
            rp_glide = (uint16_t)easel_rp_glide(rp_prof);
            rp_next = now + (easel_rp_on_beat(rp_prof) ? rp_ival() / 2u : rp_ival());
        }
    }
#ifdef PLAT_HOST
    {
        int8_t e0[EASEL_MX_SRC_COUNT][EASEL_MX_DST_COUNT], e1[EASEL_MX_SRC_COUNT][EASEL_MX_DST_COUNT];
        int32_t lim, j;
        uint32_t s, d;
        host_rp_eff(e0);
#endif
    for (k = 0; k < EASEL_PR_CORDS; k++)
        rp_move(k, dt);
#ifdef PLAT_HOST
        host_rp_dups += host_rp_eff(e1) != 0;
        lim = (int32_t)((uint32_t)rp_glide * dt / 1000u) + 1;   /* (a glide's step this frame, at most) */
        for (s = 0; s < EASEL_MX_SRC_COUNT; s++)
            for (d = 0; d < EASEL_MX_DST_COUNT; d++) {
                j = e1[s][d] - e0[s][d];
                j = (j < 0 ? -j : j) - lim;
                if (d != EASEL_MX_DST_PITCH && j > (int32_t)host_rp_jump)
                    host_rp_jump = (uint32_t)j;
            }
    }
#endif
}

static int rp_armed(uint32_t now)             /* RESTORE / CLEAR waiting for its second turn */
{
    return rp_arm && (int32_t)(rp_arm_until - now) > 0 && ui.acts == rp_arm_acts;
}
static int rp_confirm(int what, const char *q)   /* a second turn of the same, nothing else between: 1 do it */
{
    uint32_t now = plat_ms();
    if (rp_arm == what && (int32_t)(rp_arm_until - now) > 0 && ui.acts == rp_arm_acts + 1u) {
        rp_arm = RP_ARM_NONE;
        return 1;
    }
    rp_arm = (uint8_t)what;
    rp_arm_until = now + RP_ARM_MS;
    rp_arm_acts = ui.acts;
    app_say(q, "TURN AGAIN");
    return 0;
}

static void rp_say_n(const char *a, uint32_t n, const char *unit)
{
    char t[24], d[12];
    int_text((int32_t)n, d);
    text_set(t, d);
    text_cat(t, unit);
    app_say(a, t);
}

static void rp_generate(void)
{
    easel_rp_act_t a;
    if (!rp_int) {
        app_say("RANDOM PATCH", "INTENSITY 0");
        return;
    }
    rp_session();
    rp_activity(&a);
    rp_changes += easel_rp_generate(&rp, rp_tgt, rp_prof, rp_int, &a);
    rp_pin = 0;
    rp_glide = rp_op_glide();
    rp_ops++;
    rp_say_n("GENERATED", easel_rp_count(rp_tgt), " CORDS");
}

static void rp_mutate(void)
{
    easel_rp_act_t a;
    uint32_t n;
    if (!rp_int) {
        app_say("RANDOM PATCH", "INTENSITY 0");
        return;
    }
    rp_session();
    rp_activity(&a);
    n = easel_rp_mutate(&rp, rp_tgt, rp_prof, rp_int, &a, rp_pin);
    rp_changes += n;
    rp_glide = rp_op_glide();
    rp_ops++;
    rp_say_n("MUTATED", n, n == 1 ? " CORD" : " CORDS");
}

static void rp_evolve(int on)
{
    char t[24], d[12];
    if (!on) {
        if (rp_evolving) {
            rp_evolving = 0;
            rp_hold();                        /* at once: the patch as it is now */
            app_say("EVOLVE", "STOPPED");
        }
        return;
    }
    rp_session();
    if (!rp_evolving) {
        rp_evolving = 1;
        rp_pin = 0;
        rp_next = plat_ms() + 200u;           /* (the first event soon: it is heard to start) */
        rp_beat_mark = pulser.count + seq.steps + arp_steps;
        rp_beat_at = plat_ms();
        rp_ops++;
    }
    int_text(rp_rate, d);
    text_set(t, rp_int ? "RATE " : "INTENSITY 0, RATE ");
    text_cat(t, d);
    app_say("EVOLVE", t);
}

static void rp_clear(void)
{
    uint32_t k;
    if (!rp_confirm(RP_ARM_CLEAR, "CLEAR PATCH?"))
        return;
    rp_session();
    rp_evolving = 0;
    for (k = 0; k < EASEL_PR_CORDS; k++) {
        rp_tgt[k].state = PAT_EMPTY;
        rp_tgt[k].src = rp_tgt[k].dst = 0;
        rp_tgt[k].depth = 0;
    }
    rp_glide = RP_FAST;
    rp_ops++;
    app_say("PATCH", "CLEARED");
}

static void rp_restore(void)
{
    uint32_t k;
    if (!rp_have_back) {
        app_say("RESTORE", "NOTHING YET");
        return;
    }
    if (!rp_confirm(RP_ARM_RESTORE, "RESTORE PATCH?"))
        return;
    rp_evolving = 0;
    for (k = 0; k < EASEL_PR_CORDS; k++)
        rp_tgt[k] = rp_back[k];
    easel_rp_adopt(&rp, rp_back, ~0u);        /* (the patch before RANDOM PATCH's: its own walks' centres) */
    rp_pin = 0;
    rp_glide = RP_FAST;
    rp_ops++;
    rp_say_n("RESTORED", easel_rp_count(rp_back), " CORDS");
}

static void rp_turn(uint32_t kk, int32_t e)   /* RANDOM PATCH's K1..K4 */
{
    char t[24], d[12];
    if (kk == 0) {
        if (e > 0)
            rp_generate();
        else
            rp_restore();
    } else if (kk == 1) {
        rp_int = (uint8_t)clamp(rp_int + e, 0, 100);
        int_text(rp_int, d);
        text_set(t, d);
        text_cat(t, "%");
        app_say("INTENSITY", t);
    } else if (kk == 2) {
        if (e > 0)
            rp_mutate();
        else
            rp_clear();
    } else if (e < 0 && rp_evolving)          /* EVOLVE: down stops it, at once */
        rp_evolve(0);
    else if (e < 0) {                         /* (stopped: the rate for the next start) */
        rp_rate = (uint8_t)clamp(rp_rate + e, 1, (int32_t)EASEL_RP_RATES);
        int_text(rp_rate, d);
        text_set(t, "OFF, RATE ");
        text_cat(t, d);
        app_say("EVOLVE", t);
    } else {
        if (rp_evolving)                      /* running: faster */
            rp_rate = (uint8_t)clamp(rp_rate + e, 1, (int32_t)EASEL_RP_RATES);
        else if (e > 1)                       /* (a turn of more than one: the first starts it, the rest faster) */
            rp_rate = (uint8_t)clamp(rp_rate + e - 1, 1, (int32_t)EASEL_RP_RATES);
        rp_evolve(1);
    }
}

/* SETUP (HOME's page before EXPERIMENT): the instrument's settings that are not a sound's. K1 VOLT ART: which of
 * VOLTAGE ART's visualisers comes up after 30 s with the hands off the panel (or OFF); in the settings (set.va), kept
 * by SAVE as the octave and the wave are (SAVE on this page: the settings only, not the preset). K2 PREVIEW: up, VOLTAGE
 * ART now (any key or knob takes it away). K3 PATTERN RECALL (task 08): SOUND (a preset's load leaves the pattern) or
 * +PATTERN (a preset with a pattern brings it: pn_follow); the instrument's, kept in the state: SAVE here writes the
 * settings, and the state if it changed (no preset). K4 SETTING (saved or not): shown only. (VOLTAGE ART's 30 s: in the
 * display) */
static const char *const VA_SHORT[VA_MODES] = {"SCOPE", "XY", "RANDOM", "ART", "OFF"};
static const char *const VA_LONG[VA_MODES] = {"OSCILLOSCOPE", "LISSAJOUS", "UNCERTAINTY", "GENERATIVE ART", "OFF"};
static uint8_t va_preview_req;                /* SETUP's PREVIEW: VOLTAGE ART at this frame's end */

static const char *ex_depth_name(int32_t a) { return a == 0 ? "NONE" : a < 34 ? "SUBTLE" : a < 67 ? "MEDIUM" : "DEEP"; }

static int home_range(uint32_t kk, int32_t *v, int32_t *lo, int32_t *hi);
static const char *ps_knob_name(uint32_t kk) /* SAVE AS: K1..K4's names, the action's */
{
    int named = ps_ctx == PSC_PRESET && ps_act != PSA_DELETE;
    if (kk == 0)
        return ps_act == PSA_SAVE ? "TO" : "SLOT";
    if (kk == 3)
        return ps_ctx == PSC_PRESET && ps_act == PSA_SAVE ? "PATTERN" : "";
    return !named ? "" : kk == 1 ? "CURSOR" : "LETTER";
}

static void ps_turn(uint32_t kk, int32_t e)   /* SAVE AS: K1..K4 turned */
{
    char t[32];
    int named = ps_ctx == PSC_PRESET && ps_act != PSA_DELETE, pat = ps_ctx == PSC_PATTERN;
    if (kk == 0) {
        if (ps_act == PSA_SAVE)               /* any slot */
            ps_to = clamp(ps_to + e, 0, USER_N - 1);
        else {                                /* the slots that hold one */
            int32_t d = e > 0 ? 1 : -1, c, u;
            for (c = e > 0 ? e : -e; c > 0; c--)
                if ((u = ps_find(pat, PS_OK, ps_to + d, d)) >= 0)
                    ps_to = u;
            if (ps_act == PSA_RENAME) {
                pr_name_set(ps_name, pr_ust[ps_to] == PS_OK ? pr_uname[ps_to] : "");
                ps_cur = 0;
            }
        }
        ps_confirm = 0;
        if (pat || ps_act != PSA_SAVE) {
            ps_slot_text(ps_to, t);
            app_say(ps_act == PSA_SAVE ? "TO" : ps_act_name(), t);
        } else {
            text_set(t, pr_ust[ps_to] == PS_OK ? pr_uname[ps_to] : pr_ust[ps_to] == PS_BAD ? "DAMAGED" : "EMPTY");
            app_say("TO", t);
        }
        return;
    }
    if (kk == 3 && !pat && ps_act == PSA_SAVE) {   /* the preset's pattern: an edit of the preset (EDITED, SAVE keeps it) */
        pr_link = clamp(pr_link + e, 0, PN_N);
        if (pr_link > 0) {
            pn_slot_name(pr_link - 1, t);
            text_cat(t, pn_st[pr_link - 1] == PS_OK ? "" : " EMPTY");
        } else
            text_set(t, "NONE");
        app_say("PATTERN", t);
        return;
    }
    if (!named || kk == 3) {
        app_say(ps_act_name(), "K1: THE SLOT");
        return;
    }
    if (kk == 1)
        ps_cur = clamp(ps_cur + e, 0, (int32_t)EASEL_PR_NAME_MAX - 1);
    else {
        int32_t lo, hi, v, j;
        home_range(2, &v, &lo, &hi);
        v = clamp(v + e, 0, PS_NCHARS - 1);
        for (j = 0; j < ps_cur; j++)          /* (a letter past the end: spaces up to it) */
            if (!ps_name[j])
                ps_name[j] = ' ';
        ps_name[ps_cur] = PS_CHARS[v];
        for (v = (int32_t)EASEL_PR_NAME_MAX - 1; v >= 0 && (ps_name[v] == ' ' || !ps_name[v]); v--)
            ps_name[v] = 0;                   /* (trailing spaces dropped) */
    }
}

static void home_text(uint32_t kk, char *b)   /* HOME's pages: K1..K4's values */
{
    char t[12];
    b[0] = 0;
    if (page == PAGE_HOME) {                  /* a macro: its first target's real value */
        int32_t s, tg = 0;
        for (s = 0; s < (int32_t)MSLOTS && !tg; s++)
            tg = mac_as[kk][s].target;
        if (tg)
            prm_text(tg - 1, b);
        else
            text_cat(b, "--");
    } else if (page == PAGE_STORE) {
        int named = ps_ctx == PSC_PRESET && ps_act != PSA_DELETE;
        if (kk == 0 && ps_ctx == PSC_PATTERN) {
            pn_slot_name(ps_to, b);
            return;
        }
        if ((kk == 1 || kk == 2) && !named)
            return;
        switch (kk) {
        case 0:  text_cat(b, "U"); int_text(ps_to + 1, t); text_cat(b, t); break;
        case 1:  int_text(ps_cur + 1, b); break;
        case 2: {
            char c = ps_name[ps_cur];
            if (!c || c == ' ')
                text_cat(b, "SPACE");
            else {
                t[0] = c;
                t[1] = 0;
                text_cat(b, t);
            }
            break;
        }
        default:
            if (ps_ctx == PSC_PRESET && ps_act == PSA_SAVE) {   /* the preset's pattern */
                if (pr_link > 0)
                    pn_slot_name(pr_link - 1, b);
                else
                    text_cat(b, "NONE");
            }
            break;
        }
    } else if (page == PAGE_SETUP) {
        switch (kk) {
        case 0:  text_cat(b, VA_SHORT[set.va < VA_MODES ? set.va : 0]); break;
        case 1:  text_cat(b, set.va == VA_OFF ? "--" : "TURN UP"); break;
        case 2:  text_cat(b, pr_follow ? "+PATTERN" : "SOUND"); break;   /* (task 08: PATTERN RECALL) */
        default: text_cat(b, set_dirty || pr_follow != pst_follow ? "UNSAVED" : "SAVED"); break;
        }
    } else if (page == PAGE_RPATCH) {
        uint32_t now = plat_ms();
        switch (kk) {
        case 0:  text_cat(b, rp_armed(now) && rp_arm == RP_ARM_RESTORE ? "RESTORE?" : "TURN UP"); break;
        case 1:  int_text(rp_int, b); text_cat(b, "%"); break;
        case 2:  text_cat(b, rp_armed(now) && rp_arm == RP_ARM_CLEAR ? "CLEAR?" : "TURN UP"); break;
        default:
            if (!rp_evolving)
                text_cat(b, "OFF");
            else {
                text_cat(b, "RATE ");
                int_text(rp_rate, t);
                text_cat(b, t);
            }
            break;
        }
    } else if (page == PAGE_EXPER) {
        switch (kk) {
        case 0:  text_cat(b, !ex_have ? "EMPTY" : ex_same() ? "= NOW" : "STORED"); break;
        case 1:  int_text(ex_amount, b); text_cat(b, "%"); break;
        case 2:  text_cat(b, "TURN UP"); break;
        default: text_cat(b, rnd_freeze ? "ON" : "OFF"); break;
        }
    } else {                                  /* MACROS */
        easel_pr_assign_t *a = &mac_as[pm_mac][pm_slot];
        switch (kk) {
        case 0:  text_cat(b, MACRO_NAME[pm_mac]); break;
        case 1:  int_text(pm_slot + 1, b); break;
        case 2:  text_cat(b, a->target ? PRM_T[a->target - 1].name : "NONE"); break;
        default:
            if (a->depth > 0)
                text_cat(b, "+");
            int_text(a->depth, t);
            text_cat(b, t);
            text_cat(b, "%");
            break;
        }
    }
}

static int home_range(uint32_t kk, int32_t *v, int32_t *lo, int32_t *hi)
{
    *lo = 0;
    if (page == PAGE_HOME) {
        *v = mac_pos[kk];
        *hi = 100;
        return 1;
    }
    if (page == PAGE_STORE) {
        const char *c = PS_CHARS;
        int32_t i = 0;
        int named = ps_ctx == PSC_PRESET && ps_act != PSA_DELETE;
        while (c[i] && c[i] != (ps_name[ps_cur] ? ps_name[ps_cur] : ' '))
            i++;
        *v = kk == 0 ? ps_to : kk == 1 ? ps_cur : kk == 2 ? i : pr_link;
        *hi = kk == 0 ? USER_N - 1 : kk == 1 ? (int32_t)EASEL_PR_NAME_MAX - 1 : kk == 2 ? PS_NCHARS - 1 : PN_N;
        if (kk == 3)                          /* K4: the preset's pattern (SAVE AS) */
            return ps_ctx == PSC_PRESET && ps_act == PSA_SAVE;
        return kk == 0 || named;
    }
    if (page == PAGE_SETUP) {                 /* K1 the visualiser; K2 a lever; K3 PATTERN RECALL; K4 shown only */
        *v = kk == 0 ? set.va : kk == 2 ? pr_follow : 0;
        *hi = kk == 0 ? VA_MODES - 1 : 1;
        return kk < 3;
    }
    if (page == PAGE_RPATCH) {                /* K1, K3: levers (up, down); K2 the intensity; K4 EVOLVE's rate (0: off) */
        *v = kk == 0 ? rp_have_back : kk == 1 ? rp_int : kk == 2 ? 0 : rp_evolving ? rp_rate : 0;
        *hi = kk == 1 ? 100 : kk == 3 ? (int32_t)EASEL_RP_RATES : 1;
        return 1;
    }
    if (page == PAGE_EXPER) {                 /* K1: snapshot there (up: take, down: recall); K3: a lever */
        *v = kk == 0 ? ex_have : kk == 1 ? ex_amount : kk == 2 ? 0 : rnd_freeze;
        *hi = kk == 1 ? 100 : 1;
        return 1;
    }
    *v = kk == 0 ? pm_mac : kk == 1 ? pm_slot : kk == 2 ? pm_target_index(mac_as[pm_mac][pm_slot].target)
       : mac_as[pm_mac][pm_slot].depth;
    *lo = kk == 3 ? -100 : 0;
    *hi = kk == 0 ? (int32_t)MACROS - 1 : kk == 1 ? (int32_t)MSLOTS - 1 : kk == 2 ? pm_targets() - 1 : 100;
    return 1;
}

static void home_turn(uint32_t kk, int32_t e) /* HOME's pages: K1..K4 turned e */
{
    char t[24];
    if (page == PAGE_HOME) {
        mac_pos[kk] = clamp(mac_pos[kk] + e, 0, 100);
        prm_sync();                           /* (at once: the value said is the one the engine gets) */
    } else if (page == PAGE_STORE) {
        ps_turn(kk, e);                       /* (it says what it did; the name's CURSOR and LETTER: below) */
        if (kk == 0 || kk == 3 || ps_ctx != PSC_PRESET || ps_act == PSA_DELETE)
            return;
    } else if (page == PAGE_SETUP) {
        if (kk == 0) {
            int32_t v = clamp((int32_t)set.va + e, 0, VA_MODES - 1);
            if (v != set.va) {
                set.va = (uint8_t)v;
                set_dirty = 1;                /* (SAVE keeps it) */
            }
            app_say("VOLTAGE ART", VA_LONG[set.va]);
        } else if (kk == 1 && e > 0) {
            if (set.va == VA_OFF)
                app_say("VOLTAGE ART", "OFF");
            else
                va_preview_req = 1;
        } else if (kk == 2) {                 /* PATTERN RECALL (the state keeps it: SAVE) */
            pr_follow = clamp(pr_follow + e, 0, 1);
            app_say("PATTERN RECALL", pr_follow ? "SOUND + PATTERN" : "SOUND ONLY");
        }
        return;
    } else if (page == PAGE_RPATCH) {
        rp_turn(kk, e);                       /* (its own messages) */
        return;
    } else if (page == PAGE_EXPER) {
        if (kk == 0) {                        /* up: take; down: recall (each says what it did, or asks) */
            if (e > 0)
                ex_take();
            else
                ex_recall();
            return;
        }
        if (kk == 2) {
            if (e > 0)
                ex_mutate();
            return;
        }
        if (kk == 1) {
            ex_amount = clamp(ex_amount + e, 0, 100);
            int_text(ex_amount, t);
            text_cat(t, "% ");
            text_cat(t, ex_depth_name(ex_amount));
            app_say("AMOUNT", t);
            return;
        }
        rnd_freeze = e > 0 ? 1u : 0u;
        app_say("FREEZE", rnd_freeze ? "ON" : "OFF");
        return;
    } else {                                  /* MACROS */
        easel_pr_assign_t *a = &mac_as[pm_mac][pm_slot];
        switch (kk) {
        case 0:  pm_mac = clamp(pm_mac + e, 0, (int32_t)MACROS - 1); break;
        case 1:  pm_slot = clamp(pm_slot + e, 0, (int32_t)MSLOTS - 1); break;
        case 2:
            a->target = (uint8_t)pm_target_at(clamp(pm_target_index(a->target) + e, 0, pm_targets() - 1));
            if (!a->target)
                a->depth = 0;
            else if (!a->depth)
                a->depth = 100;               /* (a new target: full depth, to be heard) */
            break;
        default: if (a->target) a->depth = (int8_t)clamp(a->depth + e, -100, 100); break;
        }
        prm_sync();
    }
    home_text(kk, t);
    app_say(page == PAGE_HOME ? MACRO_NAME[kk] : MOD_NAME[page][kk], t);
}

/* THE CLOCK'S VALUES (task 07): an engine's TEMPO as it plays, its own (FREE) or the master's (CLOCK: "CLK 120", or
 * "MIDI 121" measured, "MIDI --" before a tempo); the PULSER's MODE and PERIOD, on its page and on STAGES (K4, K3: the same
 * knobs, the same values). On the clock the pulser fires at its division whatever TRIG or CYCLE says ("CLK TRIG", "CLK
 * CYCLE": the same), and PERIOD is its division there ("ARP 1/16": the ARP's DIVISION, or its own), PERIOD's modulation
 * unused (the pulser's display says so) */
static int32_t midi_bpm(void)
{
    return clk.per > 0.0f ? (int32_t)(44100.0f * 60.0f / (clk.per * (float)EASEL_CLOCK_PPQN) + 0.5f) : 0;
}
static void tempo_text(int32_t sync, int32_t own, char *b)
{
    char t[12];
    b[0] = 0;
    if (sync == ES_CLOCK && sync_i == SYNC_MIDI) {
        text_cat(b, "MIDI ");
        if (midi_bpm() > 0) {
            int_text(midi_bpm(), t);
            text_cat(b, t);
        } else
            text_cat(b, "--");
    } else if (sync == ES_CLOCK) {
        text_cat(b, "CLK ");
        int_text((int32_t)mc_bpm(), t);
        text_cat(b, t);
    } else {
        int_text(own, t);
        text_cat(b, t);
        text_cat(b, " BPM");
    }
}
static int pul_on_clock(void) { return pul_sync == ES_CLOCK && pulse_mode_i != EASEL_PULSER_OFF; }
static void pulse_knob_text(uint32_t kk, char *b)   /* kk 0 MODE, 1 PERIOD */
{
    b[0] = 0;
    if (kk == 0u) {
        if (pul_on_clock())
            text_cat(b, "CLK ");
        text_cat(b, PULSE_NAME[clamp(pulse_mode_i, 0, EASEL_PULSER_COUNT - 1)]);
    } else if (pul_sync == ES_CLOCK) {        /* (OFF too: the division it takes when on) */
        int32_t d = clamp(pul_div, 0, PUL_DIV_N - 1);
        if (!d)
            text_cat(b, "ARP ");
        text_cat(b, CLK_DIV_NAME[d ? d - 1 : clamp(div_i, 0, CLK_DIV_N - 1)]);
    } else
        time_text(period_ms(), b);
}
static void pulse_knob_range(uint32_t kk, int32_t *v, int32_t *lo, int32_t *hi)
{
    *lo = 0;
    if (kk == 0u) {
        *v = pulse_mode_i;
        *hi = EASEL_PULSER_COUNT - 1;
    } else if (pul_sync == ES_CLOCK) {
        *v = pul_div;
        *hi = PUL_DIV_N - 1;
    } else {
        *v = pulse_per_i;
        *hi = PERIOD_N - 1;
    }
}
static void pulse_knob_turn(uint32_t kk, int32_t e)
{
    if (kk == 0u)
        pulse_mode_i = clamp(pulse_mode_i + e, 0, EASEL_PULSER_COUNT - 1);
    else if (pul_sync == ES_CLOCK)
        pul_div = clamp(pul_div + e, 0, PUL_DIV_N - 1);
    else
        pulse_per_i = clamp(pulse_per_i + e, 0, PERIOD_N - 1);
}

static void knob_text(uint32_t k, char *b)   /* the page's knob k (EN_K1..EN_K4 as MOD_NAME numbers them) */
{
    int32_t v, w;
    char *p = b;
    if (page == PAGE_PATTERN) {              /* MODE, LENGTH, DIVISION, TEMPO (the clock's when on it) */
        b[0] = 0;
        switch (k - (uint32_t)EN_K1) {
        case 0:  text_cat(b, PAT_MODE_NAME[clamp(ptn_mode_i, 0, PAT_MODES - 1)]); break;
        case 1:  int_text(pat.steps, b); break;
        case 2:  text_cat(b, CLK_DIV_NAME[clamp(ptn_div_i, 0, CLK_DIV_N - 1)]); break;
        default: tempo_text(ptn_sync, ptn_bpm, b); break;
        }
        return;
    }
    if (page == PAGE_MCLK) {                 /* SOURCE, TEMPO, PATTERN, PULSER */
        b[0] = 0;
        switch (k - (uint32_t)EN_K1) {
        case 0:  text_cat(b, SYNC_NAME[clamp(sync_i, 0, SYNC_COUNT - 1)]); break;
        case 1:  tempo_text(ES_CLOCK, 0, b); if (sync_i != SYNC_MIDI) { b[0] = 0; int_text((int32_t)mc_bpm(), b);
                                                                             text_cat(b, " BPM"); } break;
        case 2:  text_cat(b, ES_NAME[clamp(ptn_sync, 0, ES_COUNT - 1)]); break;
        default: text_cat(b, ES_NAME[clamp(pul_sync, 0, ES_COUNT - 1)]); break;
        }
        return;
    }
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
            case 1:  text_cat(b, ES_NAME[clamp(arp_sync, 0, ES_COUNT - 1)]); break;
            case 2:  text_cat(b, CLK_DIV_NAME[clamp(div_i, 0, CLK_DIV_N - 1)]); break;
            default: tempo_text(arp_sync, arp_bpm, b); break;   /* TEMPO: its own (FREE); the clock's (CLOCK) */
            }
        }
        return;
    }
    if (module_of(page) == M_HOME || page == PAGE_SETUP || page == PAGE_RPATCH) {   /* PERFORMANCE, SAVE AS, MACROS,
                                                                                      * EXPERIMENT, RANDOM PATCH,
                                                               * SETTINGS */
        home_text(k - (uint32_t)EN_K1, b);
        return;
    }
    if (page == PAGE_PATCH) {                /* the cord in the slot picked: SOURCE, DEST, DEPTH, STATE */
        int32_t s = pat_sel;
        b[0] = 0;
        if (k != (uint32_t)EN_K4 && pat_state[s] == PAT_EMPTY) {   /* no cord: nothing to name (K1..K3 make one) */
            text_cat(b, "--");
            return;
        }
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
            if (pat_is_dup(pat_src, pat_dst, pat_state, s))   /* the pair is an earlier slot's: this one adds nothing */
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
        case 0:
        case 1:  pulse_knob_text(k - (uint32_t)EN_K1, b); break;
        case 2:  b[0] = 0; text_cat(b, EXT_NAME[pulse_ext]); break;
        default: b[0] = 0; text_cat(b, TRIG_NAME[env_trig_src]); break;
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
        case 0:  text_cat(b, TRIG_NAME[rnd_trig_src]); break;
        case 1:  int_text(rnd_pitch_st, b); text_cat(b, " ST"); break;
        case 2:  int_text(rnd_tim_pct, b); text_cat(b, "%"); break;
        default: text_cat(b, SRC_NAME[lpg1_src]); break;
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
/* the page's knob k as a slider: the value's step and its range (lo .. hi, as the knob moves it); 0 for a value only
 * shown (STAGES' NOW, CLOCK's TEMPO under the MIDI clock), *v < lo when it has no place on a scale */
static int knob_range(uint32_t k, int32_t *v, int32_t *lo, int32_t *hi)
{
    uint32_t kk = k - (uint32_t)EN_K1;
    int32_t s = pat_sel;
    *lo = 0;
    switch (page) {
    case PAGE_ENV:
        *v = kk == 0 ? env_a_i : kk == 1 ? env_s_i : kk == 2 ? env_d_i : lpg_mode_i;
        *hi = kk == 1 ? TIME_N : kk == 3 ? LPG_MODES - 1 : TIME_N - 1;
        return 1;
    case PAGE_MIX:
        *v = kk == 0 ? mix1_pct : kk == 1 ? mix2_pct : kk == 2 ? lpg2_mode_i : lpg2_src;
        *hi = kk < 2 ? PCT_MAX : kk == 2 ? EASEL_LPG_COUNT - 1 : SRC_COUNT - 1;
        return 1;
    case PAGE_PULSE:
        if (kk < 2u) {
            pulse_knob_range(kk, v, lo, hi);
            return 1;
        }
        *v = kk == 2 ? pulse_ext : env_trig_src;
        *hi = kk == 2 ? EXT_COUNT - 1 : TRIG_COUNT - 1;
        return 1;
    case PAGE_ROUTE:
        *v = kk == 0 ? rnd_trig_src : kk == 1 ? rnd_pitch_st : kk == 2 ? rnd_tim_pct : lpg1_src;
        *hi = kk == 0 ? TRIG_COUNT - 1 : kk == 1 ? 24 : kk == 2 ? PCT_MAX : SRC_COUNT - 1;
        return 1;
    case PAGE_SEQ:
        *v = kk == 0 ? seq_adv_i : kk == 1 ? seq_len : kk == 2 ? seq_pitch_st : seq_tim_pct;
        *lo = kk == 1 ? 3 : 0;
        *hi = kk == 0 ? ADV_COUNT - 1 : kk == 1 ? (int32_t)EASEL_SEQ_STAGES : kk == 2 ? 24 : PCT_MAX;
        return 1;
    case PAGE_STAGES:
        *v = kk == 0 ? seq_sel : kk == 1 ? seq_val[seq_sel] : kk == 2 ? seq_pulse_on[seq_sel] : (int32_t)seq.stage;
        *hi = kk == 1 ? PCT_MAX : kk == 2 ? 1 : (int32_t)EASEL_SEQ_STAGES - 1;
        return kk != 3;
    case PAGE_RVB:
        *v = kk == 0 ? rvb_amt : kk == 1 ? rvb_dec_i : kk == 2 ? rvb_damp : rvb_char;
        *hi = kk == 1 ? RVB_N - 1 : PCT_MAX;
        return 1;
    case PAGE_MODOSC:
    case PAGE_MODDST: {
        int id = PAGE_PARAM[page - PAGE_MODOSC][kk];
        if (id < 0) {
            *v = set.wave;
            *hi = (int32_t)WAVES - 1;
        } else {
            *v = osc_pv[id];
            *lo = OSC_PARAM[id].lo;
            *hi = OSC_PARAM[id].hi;
        }
        return 1;
    }
    case PAGE_HOME:
    case PAGE_STORE:
    case PAGE_MACRO:
    case PAGE_EXPER:                         /* (EXPERIMENT was missing here: its caps showed OSC's RATIO .. AM) */
    case PAGE_RPATCH:
    case PAGE_SETUP:
        return home_range(kk, v, lo, hi);
    case PAGE_PATCH:
        *v = kk == 0 ? pat_src[s] : kk == 1 ? pat_dst[s] : kk == 2 ? pat_depth[s] : pat_state[s];
        *lo = kk == 2 ? -100 : 0;
        *hi = kk == 0 ? EASEL_MX_SRC_COUNT - 1 : kk == 1 ? EASEL_MX_DST_COUNT - 1 : kk == 2 ? 100 : PAT_STATES - 1;
        return 1;
    case PAGE_PERF:
        *v = kk == 0 ? porta_i : kk == 1 ? glide_i : kk == 2 ? press_bi : seq_cont;
        *hi = kk == 0 ? PORTA_MODES - 1 : kk == 1 ? GLIDE_N - 1 : 1;
        return 1;
    case PAGE_CLOCK:
        *v = kk == 0 ? arp_i : kk == 1 ? arp_sync : kk == 2 ? div_i : arp_bpm;
        *lo = kk == 3 ? ARP_BPM_MIN : 0;
        *hi = kk == 0 ? EASEL_ARP_MODES - 1 : kk == 1 ? ES_COUNT - 1 : kk == 2 ? CLK_DIV_N - 1 : ARP_BPM_MAX;
        return !(kk == 3 && arp_sync == ES_CLOCK);   /* (TEMPO on the clock: the clock's, shown only) */
    case PAGE_MCLK:                          /* (TEMPO from MIDI: measured, shown only) */
        *v = kk == 0 ? sync_i : kk == 1 ? (int32_t)mc_bpm() : kk == 2 ? ptn_sync : pul_sync;
        *lo = kk == 1 ? MCLK_BPM_MIN : 0;
        *hi = kk == 0 ? SYNC_COUNT - 1 : kk == 1 ? MCLK_BPM_MAX : ES_COUNT - 1;
        return !(kk == 1 && sync_i == SYNC_MIDI);
    case PAGE_PATTERN:                       /* (TEMPO on the clock: shown only) */
        *v = kk == 0 ? ptn_mode_i : kk == 1 ? pat.steps : kk == 2 ? ptn_div_i : ptn_bpm;
        *lo = kk == 1 ? 1 : kk == 3 ? PAT_BPM_MIN : 0;
        *hi = kk == 0 ? PAT_MODES - 1 : kk == 1 ? (int32_t)EASEL_PAT_STEPS : kk == 2 ? CLK_DIV_N - 1 : PAT_BPM_MAX;
        return !(kk == 3 && ptn_sync == ES_CLOCK);
    default:
        *v = kk == 0 ? mod_ratio_i : kk == 1 ? pm_idx_q : kk == 2 ? fold_pct : am_pct;
        *hi = kk == 0 ? MOD_RATIO_N - 1 : kk == 1 ? PM_IDX_MAX : PCT_MAX;
        return 1;
    }
}

static void knob_turn(uint32_t k, int32_t e) /* the page's knob k turned e detents (mod_turn, algo_turn) */
{
    char t[12];
    if (module_of(page) == M_HOME || page == PAGE_SETUP || page == PAGE_RPATCH) {   /* (their own messages) */
        home_turn(k - (uint32_t)EN_K1, e);
        return;
    } else if (page == PAGE_PATTERN) {       /* (not during a take: its clock and grid hold still) */
        uint32_t kk = k - (uint32_t)EN_K1;
        if (ptn_taking()) {
            app_say("PATTERN", "RECORDING");
            return;
        }
        if (kk == 3u && ptn_sync == ES_CLOCK) {
            app_say("TEMPO", sync_i == SYNC_MIDI ? "MIDI CLOCK" : "CLOCK PAGE");
            return;
        }
        switch (kk) {
        case 0:  ptn_mode_i = clamp(ptn_mode_i + e, 0, PAT_MODES - 1); break;
        case 1:  pat.steps = (uint8_t)clamp((int32_t)pat.steps + e, 1, (int32_t)EASEL_PAT_STEPS); break;   /* (one
                                              * byte: the player starts the loop again if it is past the new end) */
        case 2:  ptn_div_i = clamp(ptn_div_i + e, 0, CLK_DIV_N - 1); break;
        default: ptn_bpm = clamp(ptn_bpm + e, PAT_BPM_MIN, PAT_BPM_MAX); break;
        }
        ptn_urev++;
    } else if (page == PAGE_PERF) {
        switch (k - (uint32_t)EN_K1) {
        case 0:  porta_i = clamp(porta_i + e, 0, PORTA_MODES - 1); break;
        case 1:  glide_i = clamp(glide_i + e, 0, GLIDE_N - 1); break;
        case 2:  press_bi = clamp(press_bi + e, 0, 1); break;
        default: seq_cont = clamp(seq_cont + e, 0, 1); break;
        }
    } else if (page == PAGE_CLOCK) {
        switch (k - (uint32_t)EN_K1) {
        case 0:  arp_i = clamp(arp_i + e, 0, EASEL_ARP_MODES - 1); break;
        case 1:  arp_sync = clamp(arp_sync + e, 0, ES_COUNT - 1); break;
        case 2:  div_i = clamp(div_i + e, 0, CLK_DIV_N - 1); break;
        default:                             /* TEMPO (the clock's, when on it: shown only) */
            if (arp_sync == ES_CLOCK) {
                app_say("TEMPO", sync_i == SYNC_MIDI ? "MIDI CLOCK" : "CLOCK PAGE");
                return;
            }
            arp_bpm = clamp(arp_bpm + e, ARP_BPM_MIN, ARP_BPM_MAX);
            break;
        }
    } else if (page == PAGE_MCLK) {
        switch (k - (uint32_t)EN_K1) {
        case 0:  sync_i = clamp(sync_i + e, 0, SYNC_COUNT - 1); break;
        case 1:                              /* TEMPO (MIDI's: measured, shown only) */
            if (sync_i == SYNC_MIDI) {
                app_say("TEMPO", "MIDI CLOCK");
                return;
            }
            mclk_bpm = clamp(mclk_bpm + e, MCLK_BPM_MIN, MCLK_BPM_MAX);
            break;
        case 2:  ptn_sync = clamp(ptn_sync + e, 0, ES_COUNT - 1); break;
        default: pul_sync = clamp(pul_sync + e, 0, ES_COUNT - 1); break;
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
        case 0:
        case 1:  pulse_knob_turn(k - (uint32_t)EN_K1, e); break;
        case 2:  pulse_ext = clamp(pulse_ext + e, 0, EXT_COUNT - 1); break;
        default: env_trig_src = clamp(env_trig_src + e, 0, TRIG_COUNT - 1); break;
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
            param_turn(id, e);
        else {                               /* K4 of MODDST: the main wave, as PRESET (here at its ends, not round) */
            int32_t w = clamp((int32_t)set.wave + e, 0, (int32_t)WAVES - 1);
            if (w != (int32_t)set.wave) {
                set.wave = (uint8_t)w;
                set_dirty = 1;
            }
        }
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
        case 0:  rnd_trig_src = clamp(rnd_trig_src + e, 0, TRIG_COUNT - 1); break;
        case 1:  rnd_pitch_st = clamp(rnd_pitch_st + e, 0, 24); break;
        case 2:  rnd_tim_pct = clamp(rnd_tim_pct + e, 0, PCT_MAX); break;
        default: lpg1_src = clamp(lpg1_src + e, 0, SRC_COUNT - 1); break;
        }
    } else {
        switch (k - (uint32_t)EN_K1) {
        case 0:  mod_ratio_i = clamp(mod_ratio_i + e, 0, MOD_RATIO_N - 1); break;
        case 1:  pm_idx_q = clamp(pm_idx_q + e, 0, PM_IDX_MAX); break;
        case 2:  fold_pct = clamp(fold_pct + e, 0, PCT_MAX); break;
        default: am_pct = clamp(am_pct + e, 0, PCT_MAX); break;
        }
    }
    knob_text(k, t);
    app_say(knob_name(k), t);
}

/* K1..K4 as the panel has them (KMAP): the page's knob, or, where it has none, a window: what ALGO sets there
 * (KM_ALGO), or a value only shown (KM_SHOW) */
static int k_fn(uint32_t k)                   /* k's function: the page's knob 0..3, KM_ALGO, KM_SHOW */
{
    int r = km_find(page);
    return r < 0 ? (int)(k - (uint32_t)EN_K1) : KMAP[r].k[k - (uint32_t)EN_K1];
}
static int algo_knob(void)                    /* ALGO's: the page's knob it turns; -1: the module's own (algo_turn) */
{
    int r = km_find(page);
    return r < 0 ? -1 : KMAP[r].algo;
}
static uint32_t k_of(int f)                   /* a function's encoder number, as knob_* take it (a window: its own) */
{
    return (uint32_t)EN_K1 + (uint32_t)(f >= 0 ? f : f == KM_ALGO ? algo_knob() : 3);
}
static int km_pulse(int f) { return f == KM_PPER ? 1 : f == KM_PMODE ? 0 : -1; }   /* the PULSER's knob there, -1 */
static const char *mod_name(uint32_t k)       /* the name over k (a window: ALGO, or what it shows) */
{
    int f = k_fn(k);
    return f == KM_ALGO ? "ALGO" : f == KM_PPER ? "PERIOD" : f == KM_PMODE ? "PULSER" : knob_name(k_of(f));
}
static void mod_text(uint32_t k, char *b)
{
    int f = k_fn(k);
    if (km_pulse(f) >= 0)
        pulse_knob_text((uint32_t)km_pulse(f), b);
    else
        knob_text(k_of(f), b);
}
static const char *mod_caption(uint32_t k)    /* a window's: what its value is (0: k is a knob) */
{
    int f = k_fn(k);
    return f >= 0 || km_pulse(f) >= 0 ? 0 : f == KM_ALGO ? knob_name(k_of(f)) : "STAGE";
}
static int mod_range(uint32_t k, int32_t *v, int32_t *lo, int32_t *hi)   /* 1 a slider, 0 shown only, 2 a window */
{
    int f = k_fn(k);
    if (f == KM_ALGO || f == KM_SHOW) {
        *v = *lo = *hi = 0;
        return 2;
    }
    if (km_pulse(f) >= 0) {
        pulse_knob_range((uint32_t)km_pulse(f), v, lo, hi);
        return 1;
    }
    return knob_range(k_of(f), v, lo, hi);
}
static void mod_turn(uint32_t k, int32_t e)   /* K1..K4 turned e detents */
{
    int f = k_fn(k);
    if (f == KM_ALGO)                         /* no knob there: it says which control it is */
        app_say(mod_caption(k), "TURN ALGO");
    else if (km_pulse(f) >= 0) {              /* the PULSER's own knob, from another page */
        char t[16];
        pulse_knob_turn((uint32_t)km_pulse(f), e);
        pulse_knob_text((uint32_t)km_pulse(f), t);
        app_say(mod_name(k), t);
    } else
        knob_turn(k_of(f), e);                /* (KM_SHOW: says the value, as ever) */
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
    char t[256], o[12];
    uint32_t k;
    if (ann_on() && ann_where()) {
        octave_text(o);
        t[0] = 0;
        text_cat(t, APP_NAME ". OCTAVE ");
        text_cat(t, o);
        text_cat(t, ". WAVE ");
        text_cat(t, WAVE_NAME[set.wave]);
        text_cat(t, ". ");
        text_cat(t, ". PRESET ");             /* the preset in use: its bank, number, name, edited */
        text_cat(t, PK_NAME[pr_kind]);
        if (pr_kind != PK_INIT) {
            int_text(pr_num + 1, o);
            text_cat(t, " ");
            text_cat(t, o);
            text_cat(t, " ");
            text_cat(t, pr_name);
        }
        text_cat(t, pr_mod ? ", EDITED. " : ". ");
        if (rnd_freeze)
            text_cat(t, "RANDOM FROZEN. ");
        text_cat(t, MODULE_NAME[module_of(page)]);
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

#define SAVE_HOLD_MS 600u                    /* SAVE held this long: SAVE AS */

/* PRESET, from any page: the presets that are there, round: INIT, the factory ones, the user ones (empty or damaged
 * slots left out), each loaded as it comes (the knobs' paths, the glide: pr_load). Edits not saved: the warning
 * (pr_hands: still, then PRESET loads, ALGO reverts). Nothing written to the flash (the preset in use is kept at SAVE:
 * pr_state_save) */
static int32_t pr_list(int32_t want, int32_t *kind, int32_t *num)   /* entry want's kind and number; the count */
{
    int32_t i, n = 0;
    if (want == n)
        *kind = PK_INIT, *num = 0;
    n++;
    for (i = 0; i < FACT_N; i++)
        if (pp_state(PK_FACT, i) == PS_OK) {
            if (want == n)
                *kind = PK_FACT, *num = i;
            n++;
        }
    for (i = 0; i < USER_N; i++)
        if (pp_state(PK_USER, i) == PS_OK) {
            if (want == n)
                *kind = PK_USER, *num = i;
            n++;
        }
    return n;
}

static int32_t pr_list_pos(void)              /* the preset in use in that list (not in it: the one before it) */
{
    int32_t i, k, nm, n = pr_list(-1, &k, &nm), best = 0;
    for (i = 0; i < n; i++) {
        pr_list(i, &k, &nm);
        if (k == pr_kind && nm == pr_num)
            return i;
        if (k < pr_kind || (k == pr_kind && nm < pr_num))
            best = i;
    }
    return best;
}

/* PRESET's categories: INIT; the factory's eight, four presets each (the TEST fixtures: TEST); the user presets by 16 */
static const char *const FACT_CAT[FACT_N / 4] = {"WEST COAST CLASSICS", "BELLS & METALLICS", "DARK AMBIENT",
                                                 "ORGANIC DRONES", "EXPERIMENTAL IDM", "GENERATIVE SYSTEMS",
                                                 "NOISE & EXPERIMENTAL", "MINIMAL STRUCTURES"};
static int32_t pr_cat(int32_t k, int32_t nm)  /* a preset's category: 0 INIT, then the factory's, then the banks */
{
    return k == PK_INIT ? 0 : k == PK_FACT ? 1 + nm / 4 : 1 + FACT_N / 4 + nm / 16;   /* (task 08: the user presets in
                                                                                     * groups of 16, not the store's
                                                                                     * banks of 13) */
}
static void pr_cat_name(int32_t k, int32_t nm, char *b)
{
    char n[12];
    if (k == PK_INIT)
        text_set(b, "THE STARTING SOUND");
    else if (k == PK_FACT)
        text_set(b, pr_fixtures ? "TEST" : FACT_CAT[clamp(nm / 4, 0, FACT_N / 4 - 1)]);
    else {
        text_set(b, "USER ");
        int_text(nm / 16 * 16 + 1, n);
        text_cat(b, n);
        text_cat(b, "-");
        int_text(nm / 16 * 16 + 16, n);
        text_cat(b, n);
    }
}

static void pr_show(int32_t k, int32_t nm, const char *what)   /* k nm just loaded: the overlay (again), said */
{
    char t[24], d[12];
    pp_kind = k;
    pp_num = nm;
    if (!po_on)
        scr_again();                          /* (the overlay over the page: drawn whole) */
    po_on = 1;                                /* the overlay, for PO_MS from now */
    po_until = plat_ms() + PO_MS;
    po_mark = acts_other(PG_ENCS);
    if (what) {
        app_say(what, pr_name);
        return;
    }
    text_set(t, k == PK_INIT ? "INIT" : k == PK_FACT ? "F" : "U");   /* (short: the header keeps it with the name) */
    if (k != PK_INIT) {
        int_text(nm + 1, d);
        text_cat(t, d);
    }
    app_say(t, k == PK_INIT ? "" : pr_name);
}

static void pr_step(int32_t e)                /* PRESET: e on in the round (INIT, the factory's, the user's) */
{
    int32_t k = PK_INIT, nm = 0, n, i;
    n = pr_list(-1, &k, &nm);
    i = ((pr_list_pos() + e) % n + n) % n;
    pr_list(i, &k, &nm);
    if (!pr_load(k, nm)) {
        app_say("PRESET", "NOT LOADED");
        return;
    }
    pn_follow();                              /* (PATTERN RECALL: its pattern, if asked for) */
    pr_show(k, nm, 0);
}

static void pr_jump(int32_t e)                /* ALGO over the overlay: e categories on (their first presets; back:
                                               * to this one's first, then the one before's), round */
{
    int32_t k = PK_INIT, nm = 0, n = pr_list(-1, &k, &nm), i = pr_list_pos(), c, j, pk, pn;
    char t[24];
    for (c = e > 0 ? e : -e; c > 0; c--)
        for (j = 0; j < n; j++) {             /* (at most once round) */
            i = ((i + (e > 0 ? 1 : -1)) % n + n) % n;
            if (i == 0)
                break;
            pr_list(i, &k, &nm);
            pr_list(i - 1, &pk, &pn);
            if (pr_cat(k, nm) != pr_cat(pk, pn))
                break;
        }
    pr_list(i, &k, &nm);
    if (!pr_load(k, nm)) {
        app_say("PRESET", "NOT LOADED");
        return;
    }
    pn_follow();
    pr_cat_name(k, nm, t);
    pr_show(k, nm, t);
}

static void pr_revert(void)                   /* the warning's ALGO: the preset in use, as stored (the sound only:
                                               * PATTERN RECALL not asked) */
{
    po_link_st = POL_NONE;
    if (pr_load(pr_kind, pr_num))
        pr_show(pr_kind, pr_num, "REVERTED");
    else
        app_say("REVERT", "NOT STORED");
}

static void pr_hands(uint32_t enc, int32_t e) /* PRESET turned; ALGO over PRESET's overlay or the edits' warning */
{
    uint32_t now = plat_ms();
    if (pg_state != PG_IDLE && pr_mod) {      /* the warning up */
        if (pg_state == PG_READY) {           /* both still long enough: a deliberate turn, as the warning says */
            pg_state = PG_IDLE;
            if (enc == EN_PRESET)
                pr_step(e);
            else if (pg_from == EN_PRESET)
                pr_revert();
            else
                pr_jump(e);
            return;
        }
        pg_last = now;                        /* ARMED: still the gesture that raised it (either encoder) */
        pg_mark = acts_other(PG_ENCS);
        return;
    }
    if (pr_mod) {                             /* edits not saved: nothing loaded yet, the warning */
        app_say("UNSAVED EDITS", "PAUSE, TURN AGAIN");
        pg_state = PG_ARMED;
        pg_from = (uint8_t)enc;
        pg_last = now;
        pg_mark = acts_other(PG_ENCS);
        return;
    }
    pg_state = PG_IDLE;
    if (enc == EN_PRESET)
        pr_step(e);
    else
        pr_jump(e);
}
static int32_t module_btn(uint32_t b)        /* the module button b opens, -1: not a module's */
{
    int32_t m;
    for (m = 0; m < MODULES; m++)
        if (MODULE_BUTTON[m] == b)
            return m;
    return -1;
}

/* the pattern's transport, the main loop's side: REC and PLAY (input), a STEP take, the clear's question. A request to
 * the audio interrupt waits if the one before is not taken yet (ptn_flush, each input pass: at most a block). During a
 * take REC and PLAY act as they go down (the loop ends where the hand is); else a short press acts as it comes up and
 * a hold (PAT_HOLD_MS) does the other thing instead, never both */
#define PAT_HOLD_MS 600u                      /* (as SAVE's) */
#define PAT_ASK_MS 3000u
static uint32_t ptn_clr_mark, ptn_clr_until;
static void ptn_flush(void)
{
    if (ptn_pend != PQ_NONE && ptn_req == PQ_NONE) {
        ptn_req = ptn_pend;
        ptn_pend = PQ_NONE;
    }
}
static void ptn_post(uint8_t q)
{
    ptn_pend = q;
    ptn_flush();
}
static void step_say(const char *a)           /* STEP: where the cursor is */
{
    char t[16], n[12];
    text_set(t, "STEP ");
    int_text((int32_t)ptn_cur + 1, n);
    text_cat(t, n);
    app_say(a, t);
}
static void ptn_step_end(int play)            /* a STEP take ends (the cursor: its length) */
{
    ptn_take.steps = (uint8_t)(ptn_cur > EASEL_PAT_STEPS ? EASEL_PAT_STEPS : ptn_cur);
    ptn_stepping = 0;
    ptn_post(play ? PQ_STEP_END_PLAY : PQ_STEP_END);
}
static void ptn_step_key(uint8_t note, uint8_t vel)   /* a key down in a STEP take: a note on the cursor's step */
{
    if (easel_pat_step_add(&ptn_take, ptn_cur, note, vel))
        return;
    ptn_cur++;
    if (ptn_cur >= EASEL_PAT_STEPS) {         /* 64 steps: the take ends */
        ptn_step_end(0);
        return;
    }
    step_say("NOTE");
}
static void ptn_step_rest(int32_t e)          /* ALGO in a STEP take: + silences, - back (the step's note undone) */
{
    int fwd = e > 0;
    for (; e > 0; e--) {
        ptn_cur++;
        if (ptn_cur >= EASEL_PAT_STEPS) {
            ptn_step_end(0);
            return;
        }
    }
    for (; e < 0 && ptn_cur > 0; e++) {
        ptn_cur--;
        easel_pat_step_undo(&ptn_take, ptn_cur);
    }
    step_say(fwd ? "REST" : "BACK");
}
static void ptn_rec_down(void)                /* REC goes down */
{
    if (ptn_req != PQ_NONE || ptn_pend != PQ_NONE) {
        ptn_defer |= 1u;                      /* (the last one not taken yet, a few ms: this one right after it) */
        return;
    }
    if (ptn_clr == PC_ASK) {                  /* the clear asked: REC again; done at the pass's end (ptn_buttons), if
                                               * nothing else came with it */
        ptn_clr = PC_SURE;
        ui.rec_down = 0;
        return;
    }
    if (ptn_stepping) {
        ptn_step_end(0);
        ui.rec_down = 0;
        return;
    }
    if (ptn_state == PS_ARM || ptn_state == PS_REC) {   /* a LIVE take ends here */
        ptn_post(PQ_REC_END);
        ui.rec_down = 0;
        return;
    }
    ui.rec_down = 1;                          /* else: up short, a take; held, the clear's question */
    ui.rec_long = 0;
    ui.rec_at = plat_ms();
}
static void pn_cancel(void);
static void ptn_rec_short(void)               /* REC up, short: a take, LIVE or STEP (MODE) */
{
    pn_cancel();                              /* (task 08: a bank's pattern still waiting: the take comes first) */
    if (ptn_mode_i == PAT_LIVE) {
        ptn_post(PQ_REC);
        app_say("REC", "PLAY A NOTE");
        return;
    }
    ptn_take.n = 0;                           /* STEP: from step 1, on the PATTERN page (the steps, ALGO's rests) */
    ptn_take.steps = 1;
    ptn_cur = 0;
    ptn_stepping = 1;
    ptn_post(PQ_STEP);
    page = PAGE_PATTERN;
    step_say("STEP REC");
}
static void ptn_play_down(void)               /* PLAY goes down */
{
    if (ptn_req != PQ_NONE || ptn_pend != PQ_NONE) {
        ptn_defer |= 2u;
        return;
    }
    if (ptn_stepping) {                       /* a take ends and plays at once */
        ptn_step_end(1);
        return;
    }
    if (ptn_state == PS_ARM || ptn_state == PS_REC) {
        ptn_post(PQ_REC_END_PLAY);
        return;
    }
    ui.play_down = 1;                         /* else: up short, play / stop; held, the drone */
    ui.play_long = 0;
    ui.play_at = plat_ms();
}
static void ptn_play_short(void)              /* PLAY up, short: play / stop */
{
    if (ptn_state == PS_PLAY) {
        ptn_post(PQ_STOP);
        app_say("PATTERN", "STOP");
    } else if (!pat.n)
        app_say("PATTERN", "EMPTY: REC");
    else {
        ptn_post(PQ_PLAY);
        app_say("PATTERN", ptn_midi() && !clk.running ? "WAIT MIDI CLOCK" : "PLAY");
    }
}
/* input, each pass, after the presses and the count of the hands' events (ui.acts): holds and releases; the clear's
 * question. The clear is done only if REC alone did anything since the question (held, let go, pressed again: one
 * event each) and nothing else is held as it goes down: any other button, key or knob, before or with it, keeps the
 * pattern */
static void ptn_buttons(uint32_t btn, uint32_t keys, uint32_t now)
{
    if (ptn_clr == PC_SURE) {
        if (ui.acts == ptn_clr_mark + 1u && btn == 1u << B_REC && !keys) {
            pn_cancel();                      /* (a load waiting: dropped; the pattern NEW, empty) */
            pn_detach();
            ptn_post(PQ_CLEAR);
            app_say("PATTERN", "CLEARED");
        } else
            app_say("PATTERN", "KEPT");
        ptn_clr = PC_NONE;
    }
    if (ui.play_down) {
        if (btn >> B_PLAY & 1u) {
            if (!ui.play_long && now - ui.play_at >= PAT_HOLD_MS) {   /* held: the drone, as PLAY did before */
                ui.play_long = 1;
                drone_on ^= 1u;
                app_say("DRONE", drone_on ? "ON" : "OFF");
            }
        } else {
            ui.play_down = 0;
            if (!ui.play_long)
                ptn_play_short();
        }
    }
    if (ui.rec_down) {
        if (btn >> B_REC & 1u) {
            if (!ui.rec_long && now - ui.rec_at >= PAT_HOLD_MS) {     /* held: clear? (asked: REC again) */
                ui.rec_long = 1;
                ptn_clr = PC_HELD;
                ptn_clr_mark = ui.acts;
                app_say("CLEAR PATTERN?", "REC AGAIN");
            }
        } else {
            ui.rec_down = 0;
            if (!ui.rec_long)
                ptn_rec_short();
            else if (ptn_clr == PC_HELD) {    /* let go: the question stands, PAT_ASK_MS, any other control: kept (one
                                               * during the hold too, or one still held) */
                if (ui.acts == ptn_clr_mark + 1u && !btn && !keys) {
                    ptn_clr = PC_ASK;
                    ptn_clr_mark = ui.acts;
                    ptn_clr_until = now + PAT_ASK_MS;
                } else {
                    ptn_clr = PC_NONE;
                    app_say("PATTERN", "KEPT");
                }
            }
        }
    }
}
static void ptn_flags(void)                   /* main loop: what the audio did (a take's end), said */
{
    static uint8_t was = PS_STOP;
    uint8_t f = ptn_flag, st = ptn_state;
    char t[24], n[12];
    if (f != PF_NONE) {
        ptn_flag = PF_NONE;
        if (f == PF_EMPTY)
            app_say("NOTHING RECORDED", "PATTERN KEPT");
        else {
            pn_detach();                      /* (a take: a NEW pattern, out of its slot) */
            int_text(pat.n, t);
            text_cat(t, pat.n == 1 ? " NOTE " : " NOTES ");
            int_text(pat.steps, n);
            text_cat(t, n);
            text_cat(t, " ST");
            app_say(f == PF_FULL ? "PATTERN FULL" : "RECORDED", t);
        }
    } else if (st == PS_REC && was == PS_ARM)
        app_say("REC", "RECORDING");
    was = st;
}

/* PATTERN's ALGO (task 08): the bank's patterns that are there, round, each loaded as it comes (stopped: at once;
 * playing: at the loop's end, NEXT shown till then). The pattern in use not saved (NEW with notes, or edited since its
 * slot): the first turn only warns (ARMED), and ALGO turned while it keeps moving is the same gesture; still
 * PG_STILL_MS, READY: the next turn discards it and loads. Any other control, the page left, or PG_WAIT_MS: gone,
 * nothing lost. Never during a take */
static uint8_t pn_g;                          /* PG_IDLE / PG_ARMED / PG_READY */
static uint32_t pn_g_last, pn_g_mark;

static void pn_algo(int32_t e)
{
    uint32_t now = plat_ms();
    int32_t u, i, c, d = e > 0 ? 1 : -1;
    char t[24];
    if (ptn_taking()) {
        app_say("PATTERN", "RECORDING");
        return;
    }
    if (pn_g == PG_ARMED || (pn_g == PG_IDLE && pn_unsaved())) {
        if (pn_g == PG_IDLE)
            app_say("PATTERN NOT SAVED", "LET GO OF ALGO");
        pn_g = PG_ARMED;
        pn_g_last = now;
        pn_g_mark = acts_other(1u << EN_ALGO);
        return;
    }
    pn_g = PG_IDLE;
    u = pn_next ? pn_next - 1 : pn_cur ? pn_cur - 1 : d > 0 ? -1 : PN_N;
    for (c = e > 0 ? e : -e; c > 0; c--) {
        for (i = 0; i < PN_N; i++) {
            u = ((u + d) % PN_N + PN_N) % PN_N;
            if (pn_st[u] == PS_OK)
                break;
        }
        if (i == PN_N) {
            app_say("PATTERN BANK", "EMPTY");
            return;
        }
    }
    if (!pn_request(u)) {
        app_say("PATTERN", "NOT LOADED");
        return;
    }
    text_set(t, "");
    pn_slot_name(u, t);
    app_say(ptn_state == PS_PLAY ? "NEXT PATTERN" : "PATTERN", t);
}

static void pn_frame(uint32_t now)            /* each frame: a load taken by the audio; the warning ready, gone */
{
    pn_adopt();
    if (pn_g == PG_IDLE)
        return;
    if (page != PAGE_PATTERN || acts_other(1u << EN_ALGO) != pn_g_mark || !pn_unsaved() || ptn_taking() ||
        now - pn_g_last >= PG_WAIT_MS)
        pn_g = PG_IDLE;
    else if (pn_g == PG_ARMED && now - pn_g_last >= PG_STILL_MS) {
        pn_g = PG_READY;
        app_say("PATTERN NOT SAVED", "ALGO: DISCARD, LOAD");
    }
}

/* PATTERN RECALL (SETTINGS K3, task 08), after a preset's load by PRESET or ALGO over its overlay: SOUND + PATTERN and a
 * pattern of its own: that slot's pattern in (stopped: at once; playing: at the loop's end), unless the pattern in use
 * would be lost (not saved, or a take: kept) or it is that one already (as stored). What it did: the overlay's */
static void pn_follow(void)
{
    int32_t u = pr_link - 1;
    po_link_st = POL_NONE;
    if (!pr_follow || pr_link <= 0 || pr_link > PN_N)
        return;
    if (pn_st[u] != PS_OK)
        po_link_st = POL_EMPTY;
    else if ((pn_next ? pn_next : pn_cur) == u + 1 && !pn_edited())
        po_link_st = pn_next && ptn_state == PS_PLAY ? POL_NEXT : POL_IN;
    else if (ptn_taking() || pn_unsaved())
        po_link_st = POL_KEPT;
    else if (!pn_request(u))
        po_link_st = POL_EMPTY;
    else
        po_link_st = ptn_state == PS_PLAY ? POL_NEXT : POL_IN;
}

static void pn_label(char *b)                 /* the pattern in use's slot as shown: P05, P05* (edited), NEW, NEXT P07 */
{
    char n[8];
    b[0] = 0;
    if (pn_next) {
        text_cat(b, "NEXT ");
        pn_slot_name(pn_next - 1, n);
        text_cat(b, n);
    } else if (pn_cur) {
        pn_slot_name(pn_cur - 1, b);
        if (pn_edited())
            text_cat(b, "*");
    } else if (pat.n)
        text_cat(b, "NEW");
}

static void ps_set_act(int32_t e);
static void algo_turn(int32_t e)              /* ALGO: the page's structural control (its window, or the footer) */
{
    uint32_t m = module_of(page);
    int a = algo_knob();
    if (page == PAGE_PATTERN && ptn_stepping) {   /* a STEP take: silences (back: undo) */
        ptn_step_rest(e);
        return;
    }
    if (page == PAGE_PATTERN) {               /* (task 08) the pattern bank */
        pn_algo(e);
        return;
    }
    if (page == PAGE_STORE) {                 /* SAVE AS: the action */
        ps_set_act(e);
        return;
    }
    if (page == PAGE_RPATCH) {                /* RANDOM PATCH: the profile, round */
        rp_prof = (uint8_t)(((int32_t)rp_prof + e % (int32_t)EASEL_RP_PROFILES + (int32_t)EASEL_RP_PROFILES) %
                            (int32_t)EASEL_RP_PROFILES);
        app_say("PROFILE", easel_rp_name(rp_prof));
        return;
    }
    if (page == PAGE_MODOSC) {                /* the modulator's wave, round (as the main one's) */
        int32_t lo = OSC_PARAM[P_MOD_WAVE].lo, n = OSC_PARAM[P_MOD_WAVE].hi - lo + 1;
        char t[24];
        osc_pv[P_MOD_WAVE] = lo + ((osc_pv[P_MOD_WAVE] - lo + e % n) % n + n) % n;
        knob_text((uint32_t)EN_K1, t);
        app_say(MOD_NAME[page][0], t);
    } else if (a >= 0 && page != PAGE_MODDST) /* the page's structural control (KMAP), as its knob was */
        knob_turn((uint32_t)EN_K1 + (uint32_t)a, e);
    else if (m == M_OSC) {                    /* MAIN, MOD DEST: the main wave, round */
        set.wave = (uint8_t)(((int32_t)set.wave + e % (int32_t)WAVES + (int32_t)WAVES) % (int32_t)WAVES);
        set_dirty = 1;
        app_say("WAVE", WAVE_NAME[set.wave]);
    } else if (m == M_ENV) {                  /* the envelope's mode */
        env_mode_i = clamp(env_mode_i + e, 0, EASEL_ENV_MODES - 1);
        app_say("ENV MODE", ENV_MODE_NAME[env_mode_i]);
    } else if (m == M_PATCH) {                /* the slot */
        char s[24], n[12];
        pat_sel = clamp(pat_sel + e, 0, (int32_t)EASEL_MX_SLOTS - 1);
        s[0] = 0;
        text_cat(s, "SLOT ");
        int_text(pat_sel + 1, n);
        text_cat(s, n);
        text_cat(s, " ");
        text_cat(s, PAT_STATE_NAME[pat_state[pat_sel]]);
        app_say("PATCH", s);
    } else
        app_say(MODULE_NAME[m], "NO ALGO HERE");
}

static void input(void)
{
    uint32_t keys, btn = plat_buttons(), k;
    int32_t e;
    int act = 0, act_press = 0;              /* the hands did something this pass; a key's pressure moved */
    touch_poll();                            /* the sensed keys' presses, velocities and pressure */
    keys = touch_keys();
    ptn_flush();                             /* the pattern: a request waiting (and a press that came meanwhile); the
                                              * clear's question gone (another control since, or its time) */
    if (ptn_defer && ptn_req == PQ_NONE && ptn_pend == PQ_NONE) {
        uint8_t d = ptn_defer;
        ptn_defer = 0;
        if (d & 1u)
            ptn_rec_down();
        if (d & 2u)
            ptn_play_down();
    }
    if (ptn_clr == PC_ASK && (ui.acts != ptn_clr_mark || (int32_t)(plat_ms() - ptn_clr_until) >= 0)) {
        ptn_clr = PC_NONE;
        app_say("PATTERN", "KEPT");
    }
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
            if (ptn_stepping)                /* a STEP take: the note on its step too (it sounds as ever) */
                ptn_step_key(key_note[k], (uint8_t)v);
        } else if (!(keys & bit) && (ui.keys & bit)) {
            ui.prs[k] = 0;
            kbd_post(0u, key_note[k], 0u);
            plat_midi_send(0x08u | 0x80u << 8 | (uint32_t)key_note[k] << 16, TO_USB | TO_BLE);
        } else if ((keys & bit) && touch_pressure(k) != ui.prs[k]) {   /* pressure: poly aftertouch */
            ui.prs[k] = touch_pressure(k);
            ui.redraw = 1;
            act = act_press = 1;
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
        else if (k == B_REC && FM1B_BLE && (btn >> B_HOME & 1u))
            ui.rec_t = plat_ms();                /* HOME held + REC: Bluetooth, as REC alone did before the pattern
                                                  * sequencer (a press: on release; a hold switches Bluetooth) */
        else if (k == B_REC)
            ptn_rec_down();                      /* the pattern: a take, its end, the clear (ptn_buttons) */
        else if (k == B_SEQ && (btn >> B_HOME & 1u)) {   /* HOME held + SEQ: the sequencer back to stage 1 */
            seq_reset_req = 1;
            app_say("SEQ", "RESET");
        } else if (module_btn(k) >= 0) {        /* a module's button: the module (at its last page), or, already
                                                  * there, its own action (LFO, SEQ) */
            uint32_t m = (uint32_t)module_btn(k);
            if (module_of(page) != m) {
                page = m == M_HOME ? PAGE_HOME : mod_last[m];
                app_say(MODULE_NAME[m], TAB_NAME[page]);
            } else if (k == B_LFO) {             /* the pulser's manual trigger (TRIG: one cycle; CYCLE: restart) */
                pulse_manual_req = 1;
                app_say("PULSER", pulse_mode_i == EASEL_PULSER_OFF ? "OFF" : "TRIGGER");
            } else if (k == B_SEQ) {             /* the sequencer's manual advance */
                seq_step_req = 1;
                app_say("SEQ", seq_adv_i == ADV_OFF ? "OFF" : "STEP");
            } else if (k == B_HOME) {            /* HOME: PERFORMANCE, from any of HOME's pages */
                page = PAGE_HOME;
                app_say("HOME", "PERFORMANCE");
            } else
                app_say(MODULE_NAME[m], TAB_NAME[page]);
        } else if (k == B_PLAY) {
            ptn_play_down();                     /* the pattern; held, the drone (ptn_buttons) */
        } else if (k == B_SAVE) {                /* SAVE: on its release (held: SAVE AS, below) */
            ui.save_down = 1;
            ui.save_long = 0;
            ui.save_t = plat_ms();
        } else {
            app_say("BUTTON", BTN_NAME[k]);
        }
    }
    if (ui.save_down) {                      /* SAVE: a press, the settings and the preset (pr_save_button); held
                                              * SAVE_HOLD_MS, SAVE AS (the page: SAVE there writes) */
        if (btn >> B_SAVE & 1u) {
            if (!ui.save_long && plat_ms() - ui.save_t >= SAVE_HOLD_MS) {
                ui.save_long = 1;               /* (on PATTERN: the pattern's; on SAVE AS: as it is) */
                ps_open(page == PAGE_STORE ? ps_ctx : page == PAGE_PATTERN ? PSC_PATTERN : PSC_PRESET);
                app_say("SAVE HELD", ps_ctx == PSC_PATTERN ? "SAVE TO" : "SAVE AS");
            }
        } else {
            ui.save_down = 0;
            if (!ui.save_long) {
                if (ptn_busy())              /* nothing written to the flash while the pattern plays or records */
                    app_say("SAVE", "STOP THE PATTERN");
                else if (settings_save() == 0) {   /* (written only if they changed: settings_save) */
                    set_dirty = 0;
                    app_say("SAVED", "");
                    pr_save_button();        /* the pattern's slot, the preset, the state, the pattern in use */
                } else
                    app_say("SAVE", "FAILED");
            }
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
#ifdef PLAT_HOST
    if (host_clk_legacy >= 0) {              /* the tests' clk_legacy: as a knob's turn would be, here */
        int on = host_clk_legacy;
        host_clk_legacy = -1;
        sync_i = on ? SYNC_MIDI : SYNC_INT;
        arp_sync = ptn_sync = pul_sync = on ? ES_CLOCK : ES_FREE;
        if (on)
            pul_div = 0;
        act = 1;
        ui.acts++;
        ui.redraw = 1;
    }
#endif
    for (k = 0; k < NE; k++) {               /* an encoder turned: its count; PRESET also changes the wave */
        char t[12];
        if ((e = plat_enc((int)k)) == 0)
            continue;
        act = 1;
        ui.acts++;                           /* (counted here, an encoder's: so "another control" can be told apart) */
        ui.enc_acts[k]++;
        ui.turns[k] += e;
        ui.turned_at[k] = plat_ms();
        ui.redraw = 1;
        if (k == EN_ALGO && FM1B_BLE_CENTRAL && ui.looking) {
            btdev_choose(btdev_pick() + e);
            ble_device_say();
        } else if (k == EN_SELECT) {             /* the module's pages, round (SAVE AS: from PERFORMANCE) */
            uint32_t m = module_of(page), ring = MODULE_RING[m], i = page_index(page);
            if (ring > 1u) {
                if (i >= ring)
                    i = 0;
                page = MODULE_PAGES[m][((int32_t)i + e % (int32_t)ring + (int32_t)ring) % (int32_t)ring];
                app_say(MODULE_NAME[m], TAB_NAME[page]);
            } else
                app_say(MODULE_NAME[m], "ONE PAGE");
        } else if (k == EN_ALGO && (po_on || pg_state != PG_IDLE) && !(page == PAGE_PATTERN && ptn_stepping)) {
            pr_hands(EN_ALGO, e);                /* over PRESET's overlay: a category; in the edits' warning: as it
                                                  * says (pr_hands) */
        } else if (k == EN_ALGO) {               /* the page's structural control (a STEP take's REST / BACK always:
                                                  * a recording's, never a preset's; the overlay, the warning gone, as
                                                  * for any other control) */
            if (po_on || pg_state != PG_IDLE) {
                po_on = 0;
                pg_state = PG_IDLE;
                scr_again();
            }
            algo_turn(e);
        } else if (is_mod_enc(k)) {
            mod_turn(k, e);
        } else if (k == EN_PRESET) {             /* the presets, from any page (pr_hands) */
            pr_hands(EN_PRESET, e);
        } else {
            int_text(ui.turns[k], t);
            app_say(ENC_NAME[k], t);
        }
    }
    if (keys != ui.keys || btn != ui.btn) {
        ui.redraw = 1;
        act = 1;                             /* (a key or a button, down or up) */
    }
    if (act) {
        ui.act_at = plat_ms() HOST_ACT_SKEW;     /* (it can be a millisecond past the frame's own `now`: hands_idle) */
        if (keys != ui.keys || btn != ui.btn || act_press)
            ui.acts++;                       /* (a key, a pressure, a button; the encoders counted above) */
    }
    ptn_buttons(btn, keys, plat_ms());       /* REC and PLAY: their holds and releases (after the count: the clear's
                                              * question starts from this pass's) */
    ui.keys = keys;
    ui.btn = btn;
    mod_last[module_of(page)] = page;        /* (where the module's button comes back to) */
    /* the lights: the buttons held; the module shown, lit for as long as it is (whatever else is lit); then what is on:
     * SAVE while something is not saved, PLAY (green) while the drone sounds. The rest glow, readable in the dark */
    ui.led_mask = btn | 1u << MODULE_BUTTON[module_of(page)] | (set_dirty || pr_mod || ptn_dirty() || pr_follow != pst_follow ? 1u << B_SAVE : 0u) |
                  (drone_on || ptn_state == PS_PLAY ? 1u << B_PLAY : 0u) |
                  (ptn_clr != PC_NONE || (ptn_taking() && plat_ms() % 500u < 250u) ? 1u << B_REC : 0u);   /* PLAY: the
                  * drone or the pattern playing; REC: a take, flashing (2 a second); lit, the clear asked */
    plat_glow(1);
    plat_leds(ui.led_mask, keys);
}

void app_input_only(void) { input(); }

/* the hands' idle time at now: ms since the last key, pressure, button or encoder. now is the frame's (read before
 * input()), and the device's clock can tick while input() runs, so the last act can be stamped after it: that is 0 ms
 * idle, not 2^32 - 1 (the cause of VOLTAGE ART's flashes up for a frame while encoders turned) */
static uint32_t hands_idle(uint32_t now)
{
    uint32_t d = now - ui.act_at;
    return (int32_t)d < 0 ? 0u : d;
}

/* ------------------------------------------------------------- the screen --- */
/* EASEL's panel, after the Buchla Music Easel 208: aluminium, the silkscreen's dark blue, the slider caps' red, green,
 * yellow and black; EASEL Sans; no gradients. Every page is the panel's (below: the header, the module's band, its
 * display, K1..K4's columns, the footer), each region drawn only when what it shows has changed, from the one canvas
 * strip (APP_CANVAS_PX: 240 x 120 at most, no framebuffer). (The provisional pages, their tabs, sliders and status
 * area, are gone: KEYBOARD and ARP / CLOCK are the panel's too.) */
#define C_ALU RGB(0xC5, 0xC9, 0xCA)          /* the panel */
#define C_BLUE RGB(0x17, 0x47, 0x7E)         /* the silkscreen: names, scales, rules */
#define C_RED RGB(0xBD, 0x24, 0x2B)
#define C_GREEN RGB(0x28, 0x7B, 0x49)
#define C_YEL RGB(0xE5, 0xC5, 0x2C)
#define C_BLK RGB(0x17, 0x19, 0x1B)          /* values, the slots, the scope's window */
#define C_KEY RGB(0xE6, 0xE8, 0xE8)          /* the jacks' rings, a lamp's face */
#define SC_X 10                              /* the oscillator's picture (the OSC design, below) */
#define SC_Y 59
#define SC_W 220
#define SC_H 59
#define AREA_MS 50u                          /* the header: 20 a second at most */
#define SCOPE_MS 40u                         /* the picture: 25 a second at most */

static struct {
    uint8_t page;                            /* the page drawn (0xFF: none yet: everything again) */
    char hdr[80], lab[80], tabs[48];         /* what the header, the labels and the tabs show */
    uint32_t area;                           /* the provisional status's signature */
    struct { const char *name; char val[24]; int32_t y, ro; } sld[4];
    uint32_t hdr_at, lab_at, area_at, sc_at;
    uint32_t px;                             /* pixels sent to the panel since boot */
    uint32_t n_hdr, n_lab, n_area, n_tabs, n_sld, n_scope, n_full;   /* each region drawn */
    uint32_t box, box_at, n_box;             /* ENV / LPG: the display's signature, when drawn, how often */
    char foot[40];                           /* what the panels' footer shows */
    uint32_t sc_last_dec;                    /* the last picture's samples per point, its period (x 100) and trigger */
    int32_t sc_last_per100, sc_last_k0_100;
    uint32_t hm_sig[5], hm_at, n_hm, hm_px;  /* HOME: each activity cell's signature as drawn; when; how often, pixels */
    char band[48];                           /* HOME's band: what it shows */
    int8_t pf_lamp[EASEL_MX_DST_COUNT];      /* PATCH: each destination's lamp as drawn, when the field was last drawn */
    uint32_t pf_at, lamp_at, n_pf, n_lamp, pf_px;   /* whole, lamps; how often each; their pixels */
    uint32_t n_pfa;                          /* PATCH: the moving cords' rows drawn (an animation's frames) */
} scr;

static int text_same(const char *a, const char *b)   /* (the FM-1's libc has no strcmp) */
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static void text_set(char *d, const char *s)
{
    d[0] = 0;
    text_cat(d, s);
}

static void ui_blit(uint32_t x, uint32_t y)   /* the canvas to the panel, counted */
{
    scr.px += cv_w * cv_h;
    cv_blit(x, y);
}

static void text_mid(int32_t x, int32_t y, int32_t w, const felucca_font_t *f, const char *s, uint16_t c)
{
    cv_text(x + (w - text_w(f, s)) / 2, y, f, s, c);
}

static void text_right(int32_t xr, int32_t y, const felucca_font_t *f, const char *s, uint16_t c)
{
    cv_text(xr - text_w(f, s), y, f, s, c);
}

static void fixed_text(int32_t v, int32_t w, char *b)   /* v / w with w's decimals (1000: 1.500 -> 1.50) */
{
    char *p;
    int_text(v / w, b);
    for (p = b; *p; p++)
        ;
    *p++ = '.';
    for (v %= w, w /= 10; w; w /= 10)
        *p++ = (char)('0' + v / w % 10);
    if (p[-1] == '0' && p[-4] == '.')
        p--;
    *p = 0;
}

/* the header. Beside the note, on every page, the pattern's transport while it is not stopped: a lamp and REC (red),
 * STEP (red) or PLAY (green); nothing when stopped (the header as before) */
static const char *ptn_tag(void)
{
    return ptn_stepping ? "STEP" : ptn_state == PS_ARM || ptn_state == PS_REC ? "REC" : ptn_state == PS_PLAY ? "PLAY" : 0;
}

static void header_text(char *t)
{
    int32_t note = voice_note;
    char n[12];
    t[0] = 0;
    if (ui.msg_until) {
        text_cat(t, ui.msg[0]);
        text_cat(t, "|");
        text_cat(t, ui.msg[1]);
    } else {
        text_cat(t, MODULE_NAME[module_of(page)]);
        text_cat(t, "|");
        if (note >= 0)
            note_name(note, n);
        else {
            n[0] = 0;
            text_cat(n, "OCT ");
            octave_text(n + 4);
        }
        text_cat(t, n);
        if (ptn_tag())                        /* (the pattern's transport, when it is not stopped) */
            text_cat(t, ptn_tag());
    }
    if (FM1B_BLE)
        text_cat(t, plat_ble_connected() ? "|B" : "|b");
}



/* ---------------------------------------------- the Complex Oscillator's screens --- */
/* MAIN, MOD OSC and MOD DEST: the approved design (a 240 x 240 reference), to its rows and columns:
 *   EASEL, caps 7..22 in the header's rows 7..28 (at the right: the octave, the note, or a message for a moment)
 *   the module's band: 10, 32, 220 x 20
 *   the oscillator: 10, 59, 220 x 59: dark blue on a discreet grid, on aluminium
 *   K1..K4 centred at x 36, 92, 148, 204: the name at 126, the slot 143..190 with five ticks, a 26 x 9 cap, the value
 *   at 198, a banana jack at 220
 *   the footer 229..239: the page and its number
 * The faces: EASEL Sans (app/easel_font.h, from TeX Gyre Heros: fonts/NOTICE.md), bold for names, regular for values.
 * Text is placed by its capitals' top row (cap_row: measured from the faces). Regions: the header (rows 0..31), the
 * picture, each column (56 x 91 from row 138); the band, the names (rows 120..137, the whole width: a name may be wider
 * than its column, never touching the next), the footer and the margins only with a new page. */
#define O_TICK RGB(0x8E, 0xA4, 0xBE)         /* the scales' ticks */
#define O_GRID RGB(0xAE, 0xB9, 0xC4)         /* the oscillator's grid */
#define O_LIGHT RGB(0xF4, 0xF6, 0xF7)        /* the band's lettering */
#define O_COL_X 8
#define O_COL_W 56
#define O_LAB_ROW 120                        /* the names' strip, rows 120..137 */
#define O_COL_Y 138
#define O_COL_H 91
#define O_LAB_GAP 8                          /* the least room between two names (less reads as one) */
#define O_LAB_Y 126
#define O_TR_T 143
#define O_TR_B 190
#define O_VAL_Y 198
#define O_JACK_Y 220
#define O_FOOT_Y 229
static const uint16_t O_CAP[4] = {C_BLUE, C_RED, C_GREEN, C_YEL};   /* K1..K4: caps and jacks */
static const uint16_t O_TINT[4] = {RGB(0x8F, 0xA9, 0xCC), RGB(0xEA, 0x9C, 0xA0), RGB(0x9F, 0xCB, 0xAE),
                                   RGB(0xF6, 0xE8, 0xA6)};   /* each cap's index line */

static int32_t cap_row(const felucca_font_t *f, int last)   /* the first (last) lit row of H in f's cell */
{
    uint32_t gi = glyph(f, 'H');
    const uint8_t *gd = f->data + f->off[gi];
#ifdef FONT_TRIM
    return last ? (int32_t)gd[1] + (int32_t)gd[2] - 1 : (int32_t)gd[1];
#else
    uint32_t bpr = (f->bw[gi] + 1u) / 2u, r, i, first = f->h, end = 0;
    for (r = 0; r < f->h; r++)
        for (i = 0; i < bpr; i++)
            if (gd[r * bpr + i]) {
                first = r < first ? r : first;
                end = r;
            }
    return (int32_t)(last ? end : first);
#endif
}

static int32_t cap_h(const felucca_font_t *f) { return cap_row(f, 1) - cap_row(f, 0) + 1; }

static void text_at(int32_t x, int32_t cap_y, const felucca_font_t *f, const char *s, uint16_t c, int align)
{                                             /* capitals from row cap_y; align 0 left, 1 centred on x, 2 right */
    int32_t w = text_w(f, s);
    cv_text(align == 1 ? x - w / 2 : align == 2 ? x - w : x, cap_y - cap_row(f, 0), f, s, c);
}

static void cv_disk(int32_t cx, int32_t cy, int32_t q, uint16_t c)   /* the pixels with 4 (dx^2 + dy^2) <= q */
{
    int32_t dy, dx;
    for (dy = -8; dy <= 8; dy++) {
        if (4 * dy * dy > q)
            continue;
        for (dx = 0; 4 * ((dx + 1) * (dx + 1) + dy * dy) <= q; dx++)
            ;
        cv_rect(cx - dx, cy + dy, 2 * dx + 1, 1, c);
    }
}

/* THE NAME (task 09): LESAEFM1, one word: LESAE in the silkscreen's blue, FM1 in the caps' red (as BOOT ART writes it),
 * at the top left of every page, VOLTAGE ART and the overlays */
static int32_t brand_w(const felucca_font_t *f) { return text_w(f, "LESAE") + text_w(f, "FM1"); }
static void brand_at(int32_t x, int32_t y, const felucca_font_t *f)
{
    text_at(x, y, f, "LESAE", C_BLUE, 0);
    text_at(x + text_w(f, "LESAE"), y, f, "FM1", C_RED, 0);
}

static void pnl_header_draw(void)            /* rows 0..31 */
{
    cv_begin(240, 32, C_ALU);
    int32_t room = 230 - (10 + brand_w(&ES_B21)) - 10;   /* right of the name, 10 pixels clear of it */
    brand_at(10, 7, &ES_B21);
    if (ui.msg_until) {                       /* a message: what was done (if it fits), and its value */
        const felucca_font_t *f1 = text_w(&ES_B14, ui.msg[1]) <= room ? &ES_B14 : &ES_B12;
        int32_t w0 = text_w(&ES_B12, ui.msg[0]), w1 = text_w(f1, ui.msg[1]);
        text_at(230, 12 + cap_h(&ES_B14) - cap_h(f1), f1, ui.msg[1], C_BLK, 2);
        if (w0 + 6 + w1 <= room)
            text_at(230 - w1 - (w1 ? 6 : 0), 12 + cap_h(&ES_B14) - cap_h(&ES_B12), &ES_B12, ui.msg[0], C_BLUE, 2);
    } else {
        int32_t note = voice_note;
        char n[12];
        if (note >= 0)
            note_name(note, n);
        else {
            n[0] = 0;
            text_cat(n, "OCT ");
            octave_text(n + 4);
        }
        text_at(230, 12, &ES_B14, n, C_BLUE, 2);
        if (ptn_tag()) {                      /* the pattern: lamp and word, left of the note */
            const char *g = ptn_tag();
            int32_t xr = 230 - text_w(&ES_B14, n) - 10;
            uint16_t c = ptn_state == PS_PLAY && !ptn_stepping ? C_GREEN : C_RED;
            text_at(xr, 12 + cap_h(&ES_B14) - cap_h(&ES_B12), &ES_B12, g, c, 2);
            cv_disk(xr - text_w(&ES_B12, g) - 7, 12 + cap_h(&ES_B14) / 2, 30, c);
        }
    }
    ui_blit(0, 0);
    scr.n_hdr++;
}

static void pnl_labels_draw(void)             /* a new page: K1..K4's names, centred on their sliders, none touching */
{
    const felucca_font_t *f[4];
    const char *s[4];
    int32_t w[4], i, pass;
    for (i = 0; i < 4; i++) {
        int fn = k_fn((uint32_t)EN_K1 + (uint32_t)i);
        s[i] = fn < 0 && km_pulse(fn) < 0 ? "" : mod_name((uint32_t)EN_K1 + (uint32_t)i);
        f[i] = &ES_B12;                       /* (a window: no knob to name; it names itself) */
        w[i] = text_w(f[i], s[i]);
    }
    for (pass = 0; pass < 4; pass++)          /* a clash: the wider of the two abbreviated, else a size down */
        for (i = 0; i < 4; i++) {
            int32_t l = 36 + 56 * i - w[i] / 2, r = l + w[i], j = -1;
            if (l < 2 || r > 238)
                j = i;
            else if (i < 3 && 36 + 56 * (i + 1) - w[i + 1] / 2 - r < O_LAB_GAP) {
                j = w[i + 1] > w[i] ? i + 1 : i;
                if (f[j] == &ES_B10 && !text_same(s[j], "TIMBRE MOD"))   /* already at the least: the other one */
                    j = j == i ? i + 1 : i;
            }
            if (j < 0)
                continue;
            if (text_same(s[j], "TIMBRE MOD"))
                s[j] = "TIMB MOD";
            else
                f[j] = &ES_B10;
            w[j] = text_w(f[j], s[j]);
        }
    cv_begin(240, O_COL_Y - O_LAB_ROW, C_ALU);
    for (i = 0; i < 4; i++)
        text_at(36 + 56 * i, O_LAB_Y - O_LAB_ROW + cap_h(&ES_B12) - cap_h(f[i]), f[i], s[i], C_BLUE, 1);
    ui_blit(0, O_LAB_ROW);
}

static void pnl_static(const char *title, uint16_t band)   /* a new page: the band (its colour), the names, the margins */
{
    cv_begin(240, 27, C_ALU);                 /* rows 32..58 */
    cv_rect(10, 0, 220, 20, band);
    text_at(120, (20 - cap_h(&ES_B14)) / 2, &ES_B14, title, O_LIGHT, 1);
    ui_blit(0, 32);
    pnl_labels_draw();
    lcd_fill(0, 59, 10, 61, C_ALU);           /* the margins: beside the picture, under it, beside the columns */
    lcd_fill(230, 59, 10, 61, C_ALU);
    lcd_fill(10, 118, 220, 2, C_ALU);
    lcd_fill(0, O_COL_Y, O_COL_X, O_COL_H, C_ALU);
    lcd_fill(O_COL_X + 4 * O_COL_W, O_COL_Y, 240 - O_COL_X - 4 * O_COL_W, O_COL_H, C_ALU);
    scr.px += 2u * 10u * 61u + 220u * 2u + 2u * 8u * O_COL_H;
}

static void ro_jack(int32_t x, int32_t y);

static int32_t pnl_cap_y(int32_t v, int32_t lo, int32_t hi)   /* the cap's middle row: 186 (lo) .. 147 (hi) */
{
    int32_t b = O_TR_B - 4, t = O_TR_T + 4;
    if (hi <= lo)
        return b;
    v = clamp(v, lo, hi);
    return b - ((v - lo) * (b - t) * 2 + (hi - lo)) / (2 * (hi - lo));
}

static void pnl_column(uint32_t i, const char *val, int32_t y, int ro)   /* ro: 1 a value only shown (no knob of its
                                              * own), 2 a window (no knob under it: what ALGO sets, or a value shown) */
{
    int32_t cx = O_COL_W / 2, j, oy = O_COL_Y, top = y - 4 - O_COL_Y, room = ro == 2 ? O_COL_W - 6 : O_COL_W - 2;
    const felucca_font_t *fv = text_w(&ES_R14, val) <= room ? &ES_R14
                             : text_w(&ES_R12, val) <= room ? &ES_R12 : &ES_R10;   /* the size that fits */
    cv_begin(O_COL_W, O_COL_H, C_ALU);
    if (ro == 2) {                            /* a window, as the displays' (a frame, the silkscreen's blue): no slot,
                                               * no cap, no jack; what it is, its name, its value on the values' row */
        const char *cap = mod_caption((uint32_t)EN_K1 + i), *what = k_fn((uint32_t)EN_K1 + i) == KM_ALGO ? "ALGO" : "NOW";
        const felucca_font_t *fc = text_w(&ES_B10, cap) <= room ? &ES_B10 : &ES_R10;
        cv_rect(1, 2, O_COL_W - 2, 1, C_BLUE);
        cv_rect(1, O_COL_H - 5, O_COL_W - 2, 1, C_BLUE);
        cv_rect(1, 2, 1, O_COL_H - 6, C_BLUE);
        cv_rect(O_COL_W - 2, 2, 1, O_COL_H - 6, C_BLUE);
        cv_rect(2, 3, O_COL_W - 4, 13, C_BLUE);                              /* its title strip, as the bands */
        text_at(cx, 3 + (13 - cap_h(&ES_B10)) / 2, &ES_B10, what, O_LIGHT, 1);
        if (text_w(fc, cap) > room) {         /* two words that do not fit on one line: one a line (MOD / WAVE) */
            char a[16];
            for (j = 0; cap[j] && cap[j] != ' ' && j < 15; j++)
                a[j] = cap[j];
            a[j] = 0;
            text_at(cx, 22, &ES_B10, a, C_BLUE, 1);
            text_at(cx, 34, &ES_B10, cap[j] ? cap + j + 1 : "", C_BLUE, 1);
        } else
            text_at(cx, 26, fc, cap, C_BLUE, 1);
        text_at(cx, O_VAL_Y - oy + cap_h(&ES_R14) - cap_h(fv), fv, val, C_BLK, 1);
        ui_blit(O_COL_X + i * O_COL_W, O_COL_Y);
        scr.n_sld++;
        return;
    }
    cv_rect(cx - 1, O_TR_T - oy, 3, O_TR_B - O_TR_T + 1, C_BLK);           /* the slot */
    for (j = 0; j < 5; j++)                                                  /* its scale: quarters */
        cv_rect(cx + 10, O_TR_T - oy + j * (O_TR_B - O_TR_T) / 4, 4, 1, O_TICK);
    if (ro) {                                 /* only shown: an outline where the cap would be, a neutral jack */
        cv_rect(cx - 13, top, 26, 9, C_BLUE);
        cv_rect(cx - 12, top + 1, 24, 7, C_ALU);
        cv_rect(cx - 10, top + 4, 20, 1, C_BLUE);
        text_at(cx, O_VAL_Y - oy + cap_h(&ES_R14) - cap_h(fv), fv, val, C_BLUE, 1);
        ro_jack(cx, O_JACK_Y - oy);
    } else {
        cv_rect(cx - 13, top, 26, 9, C_BLK);                                 /* the cap, its index line */
        cv_rect(cx - 12, top + 1, 24, 7, O_CAP[i]);
        cv_rect(cx - 10, top + 4, 20, 1, O_TINT[i]);
        text_at(cx, O_VAL_Y - oy + cap_h(&ES_R14) - cap_h(fv), fv, val, C_BLK, 1);   /* (on one baseline) */
        cv_disk(cx, O_JACK_Y - oy, 121, C_BLK);                              /* the banana jack: 11 pixels, */
        cv_disk(cx, O_JACK_Y - oy, 64, O_CAP[i]);                            /* its colour ring, its hole (5) */
        cv_disk(cx, O_JACK_Y - oy, 25, C_BLK);
    }
    ui_blit(O_COL_X + i * O_COL_W, O_COL_Y);
    scr.n_sld++;
}

static void pnl_sliders(int all)
{
    uint32_t i;
    for (i = 0; i < 4u; i++) {
        uint32_t k = (uint32_t)EN_K1 + i;
        int32_t v, lo, hi, y, ro;
        char val[24];
        const char *name = mod_name(k);
        ro = mod_range(k, &v, &lo, &hi);
        ro = ro == 2 ? 2 : !ro;               /* 0 a knob, 1 shown only, 2 a window */
        mod_text(k, val);
        y = pnl_cap_y(v, lo, hi);
        if (!all && scr.sld[i].name == name && scr.sld[i].y == y && scr.sld[i].ro == ro && text_same(scr.sld[i].val, val))
            continue;
        scr.sld[i].name = name;
        scr.sld[i].y = y;
        scr.sld[i].ro = ro;
        text_set(scr.sld[i].val, val);
        pnl_column(i, val, y, ro);
    }
}

/* OSC: the picture. The phase trigger: the capture began with the main oscillator at phase sc_ph0 (Q32), stepping
 * sc_inc0 a sample, so its cycle starts again (phase 0) after (2^32 - sc_ph0) / sc_inc0 samples (one more: the core's
 * output is a sample late); the picture starts there and shows two cycles (more, short ones: 96 samples at least), the
 * same part of the wave each time whatever the modulation does to its shape. No phase (never, in practice): the first
 * rising zero crossing of the points' middles. */
static float scope_span(float per)            /* samples shown */
{
    float c = 2.0f;
    while (c * per < 96.0f && c < 16.0f)
        c += 1.0f;
    return c * per;
}

static uint32_t scope_dec_for(float hz)       /* samples per point for a capture at hz: a cycle to find, then the span */
{
    float per = 44100.0f / (hz > 8.0f ? hz : 8.0f);
    uint32_t d = (uint32_t)((per + scope_span(per)) / (float)SCOPE_N) + 1u;
    return d > 64u ? 64u : d;
}

static float scope_zero(void)                 /* the fallback trigger, in samples */
{
    uint32_t i;
    int armed = 0;
    for (i = 0; i < SCOPE_N; i++) {
        int32_t mid = ((int32_t)sc_min[i] + (int32_t)sc_max[i]) / 2;
        if (mid < -1000)
            armed = 1;
        else if (armed && mid >= 0)
            return (float)(i * sc_dec);
    }
    return 0.0f;
}

static void cv_mix(int32_t x, int32_t y, uint16_t c, int32_t a)   /* c over the canvas's pixel, a / 256 */
{
    uint16_t *p;
    uint32_t bg, r, g, b;
    y += cv_oy;
    if ((uint32_t)x >= cv_w || y < cv_y0 || y >= cv_y1 || a <= 0)
        return;
    p = &cv_px[(uint32_t)y * cv_w + (uint32_t)x];
    if (a >= 256) {
        *p = swap16(c);
        return;
    }
    bg = swap16(*p);
    r = ((uint32_t)(c >> 11) * (uint32_t)a + (bg >> 11) * (256u - (uint32_t)a)) >> 8;
    g = ((uint32_t)((c >> 5) & 63u) * (uint32_t)a + ((bg >> 5) & 63u) * (256u - (uint32_t)a)) >> 8;
    b = ((uint32_t)(c & 31u) * (uint32_t)a + (bg & 31u) * (256u - (uint32_t)a)) >> 8;
    *p = swap16(r << 11 | g << 5 | b);
}

static void trace_column(int32_t x, float t, float b, uint16_t c)   /* rows t .. b (centres, t <= b) of a 1-pixel line:
                                                                      * each row lit by how much of it the line covers */
{
    int32_t r, r1 = (int32_t)b + 1;
    for (r = (int32_t)t; r <= r1; r++) {
        float cov = 1.0f + (b < (float)r ? b : (float)r) - (t > (float)r ? t : (float)r);
        cv_mix(x, r, c, cov >= 1.0f ? 256 : (int32_t)(cov * 256.0f));
    }
}

static void trace_span(float *t, float *b, float lt, float lb, int left, float rt, float rb, int right)
{                                             /* a column reaches half way to each neighbour it does not overlap */
    if (left && lb < *t)
        *t = 0.5f * (lb + *t);
    if (left && lt > *b)
        *b = 0.5f * (lt + *b);
    if (right && rb < *t)
        *t = 0.5f * (rb + *t);
    if (right && rt > *b)
        *b = 0.5f * (rt + *b);
}

static void scope_draw(int have)
{
    int32_t x, cy = SC_H / 2;
    float pt = 0.0f, pb = 0.0f, qt = 0.0f, qb = 0.0f;   /* the columns x-1 and x-2 (the trace is drawn a column late) */
    cv_begin(SC_W, SC_H, C_ALU);
    for (x = 1; x < 10; x++)                  /* the grid, 10 by 4, discreet */
        cv_rect(x * SC_W / 10, 1, 1, SC_H - 2, O_GRID);
    for (x = 1; x < 4; x++)
        cv_rect(1, x * SC_H / 4, SC_W - 2, 1, O_GRID);
    if (have) {
        float per = sc_inc0 ? 4294967296.0f / (float)sc_inc0 : 0.0f, k0, span, step, avail, inv = 1.0f / (float)sc_dec;
        float amp = (float)(SC_H / 2 - 6) / 32767.0f;
        if (per >= 2.0f && per <= 6000.0f)
            k0 = (float)(0u - sc_ph0) / (float)sc_inc0 + 1.0f;
        else {
            per = 0.0f;
            k0 = scope_zero();
        }
        avail = (float)(SCOPE_N * sc_dec) - k0 - 1.0f;
        span = per > 0.0f ? scope_span(per) : avail;
        if (span > avail) {                   /* the pitch went down since the request: the whole cycles that fit */
            float c = per > 0.0f ? (float)(int32_t)(avail / per) : 0.0f;
            span = c >= 1.0f ? c * per : avail;
        }
        step = span / (float)(SC_W - 2);
        for (x = 0; x <= SC_W - 2; x++) {         /* each column: the points it covers, min to max; the line, a column late */
            float ta = (k0 + (float)x * step) * inv, tb = (k0 + (float)(x + 1) * step) * inv, t0 = 0.0f, b0 = 0.0f;
            int32_t lo = 0, hi = 0;
            uint32_t i = (uint32_t)ta, j = (uint32_t)tb;
            if (x == SC_W - 2)
                ;                             /* (past the last column: only the last one drawn) */
            else if (tb - ta < 1.0f) {             /* under a point a column: between two, in a line */
                float f = ta - (float)i, a, b;
                if (i + 1u >= SCOPE_N) {
                    i = SCOPE_N - 2u;
                    f = 1.0f;
                }
                a = 0.5f * ((float)sc_min[i] + (float)sc_max[i]);
                b = 0.5f * ((float)sc_min[i + 1u] + (float)sc_max[i + 1u]);
                lo = hi = (int32_t)(a + (b - a) * f);
            } else {
                if (j > SCOPE_N)
                    j = SCOPE_N;
                if (i >= j)
                    i = j - 1u;
                lo = 32767;
                hi = -32767;
                for (; i < j; i++) {
                    lo = sc_min[i] < lo ? sc_min[i] : lo;
                    hi = sc_max[i] > hi ? sc_max[i] : hi;
                }
            }
            if (x < SC_W - 2) {
                t0 = (float)cy - (float)hi * amp;
                b0 = (float)cy - (float)lo * amp;
            }
            if (x) {                          /* column x-1, joined half way to x-2 and to x, inside the frame */
                float t = pt, b = pb;
                trace_span(&t, &b, qt, qb, x > 1, t0, b0, x < SC_W - 2);
                trace_column(x, t, b, C_BLUE);
            }
            qt = pt;
            qb = pb;
            pt = t0;
            pb = b0;
        }
        scr.sc_last_dec = sc_dec;
        scr.sc_last_per100 = (int32_t)(per * 100.0f + 0.5f);
        scr.sc_last_k0_100 = (int32_t)(k0 * 100.0f + 0.5f);
    }
    cv_rect(0, 0, SC_W, 1, C_BLUE);           /* the frame */
    cv_rect(0, SC_H - 1, SC_W, 1, C_BLUE);
    cv_rect(0, 0, 1, SC_H, C_BLUE);
    cv_rect(SC_W - 1, 0, 1, SC_H, C_BLUE);
    ui_blit(SC_X, SC_Y);
    scr.n_scope++;
}

static void scope(uint32_t now, int all)      /* main loop, on OSC: the capture's hand-off, the picture */
{
    if (sc_state == SC_READY && (all || now - scr.sc_at >= SCOPE_MS)) {
        SC_FENCE();
        scope_draw(1);
        SC_FENCE();
        sc_state = SC_IDLE;                   /* the buffer is the interrupt's again */
        scr.sc_at = now;
    } else if (all)
        scope_draw(0);                        /* the window, until the first capture */
    if (sc_state == SC_IDLE) {                /* the next one at once: it fills while the picture waits its turn */
        sc_dec_req = scope_dec_for(cur_hz);
        SC_FENCE();
        sc_state = SC_REQ;
    }
}


/* rows 229..239: the page (left); what the module's other controls do here (black): its button's again (LFO: TRIGGER,
 * SEQ: STEP), else ALGO's (the wave, the envelope's mode, the arpeggiator's, the macro); where SELECT is among the
 * module's pages (right) */
static void pnl_footer(int all)
{
    char t[24], n[12], c[24], sig[64];
    uint32_t m = module_of(page), ring = MODULE_RING[m], i = page_index(page);
    const char *left = TAB_NAME[page];
    c[0] = t[0] = 0;
    if (m == M_PULSE)
        text_set(c, "LFO TRIGGER");              /* (ALGO's: in the K4 window) */
    else if (page == PAGE_PATTERN && ptn_stepping)
        text_set(c, "ALGO REST");                /* (a STEP take: ALGO's silences) */
    else if (page == PAGE_PATTERN)
        text_set(c, "ALGO BANK");                /* (task 08: the pattern bank) */
    else if (page == PAGE_STORE) {
        text_set(c, "ALGO ");                    /* (SAVE AS: its action) */
        text_cat(c, ps_act_name());
    } else if (m == M_SEQ)
        text_set(c, "SEQ STEP");
    else if (page == PAGE_RPATCH) {          /* (RANDOM PATCH: ALGO the profile) */
        text_set(c, "ALGO ");
        text_cat(c, easel_rp_name(rp_prof));
    } else if (algo_knob() >= 0 || m == M_OSC || m == M_ENV) {   /* ALGO: what it sets here, now */
        text_set(c, "ALGO ");
        if (algo_knob() >= 0)
            knob_text(k_of(KM_ALGO), c + 5);
        else
            text_cat(c, m == M_OSC ? WAVE_NAME[set.wave] : ENV_MODE_NAME[env_mode_i]);
    }
    if (ring > 1u && i < ring) {
        int_text((int32_t)i + 1, t);
        text_cat(t, " / ");
        int_text((int32_t)ring, n);
        text_cat(t, n);
    }
    text_set(sig, left);
    text_cat(sig, "|");
    text_cat(sig, c);
    text_cat(sig, "|");
    text_cat(sig, t);
    if (!all && text_same(sig, scr.foot))
        return;
    text_set(scr.foot, sig);
    cv_begin(240, 11, C_ALU);
    cv_rect(10, 0, 220, 1, C_BLUE);
    text_at(10, 10 - cap_h(&ES_B10), &ES_B10, left, C_BLUE, 0);
    text_at(230, 10 - cap_h(&ES_B10), &ES_B10, t, C_BLUE, 2);
    text_at(230 - (t[0] ? text_w(&ES_B10, t) + 12 : 0), 10 - cap_h(&ES_B10), &ES_B10, c, C_BLK, 2);
    ui_blit(0, O_FOOT_Y);
}

static void box_frame(void)                   /* the display's 1-pixel frame, as the oscillator's */
{
    cv_rect(0, 0, SC_W, 1, C_BLUE);
    cv_rect(0, SC_H - 1, SC_W, 1, C_BLUE);
    cv_rect(0, 0, 1, SC_H, C_BLUE);
    cv_rect(SC_W - 1, 0, 1, SC_H, C_BLUE);
}

static uint32_t sig_mix(uint32_t h, int32_t v) { return (h ^ (uint32_t)v) * 16777619u; }

/* ENVELOPE GENERATOR: the shape the knobs set, attack, sustain and decay, each segment as wide as its time on the
 * core's time curve (easel_env_norm_from_time: 0.5 ms .. 60 s, equal ratios equal widths, a least width each); in
 * SUSTAINED mode the sustain is drawn even at 0 (the gate holds it: GATE). Over it, where the envelope really is, from
 * the snapshot: the stage, and within it the level (attack, decay: the segments are linear in level) or the sustain's
 * share done; what it has run through this time filled, a dot in the stage's knob colour. No time passes on the screen
 * that did not pass in the engine: an idle envelope is drawn still. */
#define EV_X0 6                               /* the shape's columns in the display */
#define EV_X1 213
#define EV_Y0 43                              /* level 0, level 1 */
#define EV_Y1 13
#define C_FILL RGB(0xA9, 0xBC, 0xD0)
typedef struct { int32_t xa, xs, xd, xe; } ev_geom_t;

static ev_geom_t ev_geom(void)
{
    float a = env_param_s(EP_ATTACK), su = env_param_s(EP_SUSTAIN), d = env_param_s(EP_DECAY);
    float wa = 0.15f + easel_env_norm_from_time(a), wd = 0.15f + easel_env_norm_from_time(d);
    float ws = su > 0.0f ? 0.15f + easel_env_norm_from_time(su) : env_mode_i == EASEL_ENV_SUSTAINED ? 0.2f : 0.0f;
    float k = (float)(EV_X1 - EV_X0) / (wa + ws + wd);
    ev_geom_t g;
    g.xa = EV_X0;
    g.xs = EV_X0 + (int32_t)(wa * k + 0.5f);
    g.xd = g.xs + (int32_t)(ws * k + 0.5f);
    g.xe = EV_X1;
    return g;
}

static float ev_level_at(const ev_geom_t *g, int32_t x)
{
    if (x <= g->xa || x >= g->xe)
        return 0.0f;
    if (x < g->xs)
        return (float)(x - g->xa) / (float)(g->xs - g->xa);
    if (x < g->xd)
        return 1.0f;
    return 1.0f - (float)(x - g->xd) / (float)(g->xe - g->xd);
}

static float ev_y(float l) { return (float)EV_Y0 - l * (float)(EV_Y0 - EV_Y1); }

static int32_t ev_play_x(const ev_geom_t *g, const vis_t *v)   /* where the envelope is; -1 idle */
{
    float l = fm_clampf(v->env, 0.0f, 1.0f);
    switch (v->stage) {
    case EASEL_ENV_ATTACK:  return g->xa + (int32_t)(l * (float)(g->xs - g->xa) + 0.5f);
    case EASEL_ENV_SUSTAIN: return g->xs + (int32_t)(fm_clampf(v->held, 0.0f, 1.0f) * (float)(g->xd - g->xs) + 0.5f);
    case EASEL_ENV_DECAY:   return g->xd + (int32_t)((1.0f - l) * (float)(g->xe - g->xd) + 0.5f);
    default:                return -1;
    }
}

static void env_box_draw(const vis_t *v)
{
    static const uint16_t STAGE_C[4] = {C_BLUE, C_BLUE, C_RED, C_GREEN};   /* idle, A, S, D: K1..K3's colours */
    ev_geom_t g = ev_geom();
    int32_t x, px = ev_play_x(&g, v), st = v->stage < 4u ? v->stage : 0, yl = (int32_t)ev_y(1.0f);
    cv_begin(SC_W, SC_H, C_ALU);
    cv_rect(1, EV_Y1, SC_W - 2, 1, O_GRID);  /* the grid: level 1, a half, the segments' joins */
    cv_rect(1, (EV_Y0 + EV_Y1) / 2, SC_W - 2, 1, O_GRID);
    cv_rect(g.xs, 1, 1, SC_H - 2, O_GRID);
    if (g.xd > g.xs)
        cv_rect(g.xd, 1, 1, SC_H - 2, O_GRID);
    for (x = g.xa + 1; px >= 0 && x <= px; x++) {   /* run through so far */
        int32_t y = (int32_t)ev_y(ev_level_at(&g, x)) + 1;
        cv_rect(x, y, 1, EV_Y0 - y + 1, C_FILL);
    }
    for (x = 1; x < SC_W - 1; x++) {          /* the shape: a 1-pixel line, anti-aliased as the oscillator's */
        float y = ev_y(ev_level_at(&g, x)), t = y, b = y, yl0 = ev_y(ev_level_at(&g, x - 1)),
              yr = ev_y(ev_level_at(&g, x + 1));
        trace_span(&t, &b, yl0, yl0, 1, yr, yr, 1);
        trace_column(x, t, b, C_BLUE);
    }
    {                                         /* the segments' letters, the one running in its colour */
        int32_t ly = EV_Y0 + 5;
        text_at((g.xa + g.xs) / 2, ly, &ES_B10, "A", st == EASEL_ENV_ATTACK ? STAGE_C[1] : C_BLUE, 1);
        if (g.xd - g.xs >= 8)
            text_at((g.xs + g.xd) / 2, ly, &ES_B10, "S", st == EASEL_ENV_SUSTAIN ? STAGE_C[2] : C_BLUE, 1);
        text_at((g.xd + g.xe) / 2, ly, &ES_B10, "D", st == EASEL_ENV_DECAY ? STAGE_C[3] : C_BLUE, 1);
        if (env_mode_i == EASEL_ENV_SUSTAINED && g.xd - g.xs >= text_w(&ES_R10, "GATE") + 4)
            text_at((g.xs + g.xd) / 2, yl - 3 - cap_h(&ES_R10), &ES_R10, "GATE", C_BLUE, 1);
    }
    if (px >= 0) {                            /* where it is now */
        int32_t py = (int32_t)(ev_y(fm_clampf(v->env, 0.0f, 1.0f)) + 0.5f);
        cv_disk(px, py, 49, C_BLK);
        cv_disk(px, py, 25, STAGE_C[st]);
    }
    box_frame();
    ui_blit(SC_X, SC_Y);
    scr.n_box++;
}

static void env_box(uint32_t now, int all)
{
    vis_t v;
    ev_geom_t g = ev_geom();
    uint32_t h = 2166136261u;
    vis_take(&v);
    h = sig_mix(h, g.xs);
    h = sig_mix(h, g.xd);
    h = sig_mix(h, env_mode_i);
    h = sig_mix(h, v.stage);
    h = sig_mix(h, ev_play_x(&g, &v));
    h = sig_mix(h, (int32_t)(ev_y(v.env) + 0.5f));
    if (all || (h != scr.box && now - scr.box_at >= SCOPE_MS)) {
        scr.box = h;
        scr.box_at = now;
        env_box_draw(&v);
    }
}

/* DUAL LOW PASS GATE: each channel's gate as it works: its mode (K4 of ENV for LPG 1, K3 here for LPG 2) and what
 * drives it (ROUTE's SRC 1, K4 here), the vactrol cell (how open: 0 .. 1) and what comes out of it (a peak meter, -48 ..
 * 0 dB of a channel's full level, 0.25), all from the snapshot. Channel 1 is the complex oscillator, 2 the modulator. */
#define LP_BAR_X 34                           /* the bars, in a channel's half */
#define LP_BAR_W 68

static int32_t lp_db_w(float pk)              /* a peak on the meter: -48 .. 0 dB of 0.25 */
{
    float db = pk > 1e-6f ? 6.0206f * fm_log2f(pk * 4.0f) : -120.0f;
    return (int32_t)(fm_clampf((db + 48.0f) / 48.0f, 0.0f, 1.0f) * (float)(LP_BAR_W - 2) + 0.5f);
}

static int32_t lp_cell_w(float c) { return (int32_t)(fm_clampf(c, 0.0f, 1.0f) * (float)(LP_BAR_W - 2) + 0.5f); }

static void lp_bar(int32_t x, int32_t y, int32_t w)   /* an 8-pixel bar, w lit */
{
    cv_rect(x, y, LP_BAR_W, 8, C_BLUE);
    cv_rect(x + 1, y + 1, LP_BAR_W - 2, 6, C_ALU);
    cv_rect(x + 1, y + 1, w, 6, C_BLUE);
}

static void lpg_half(int32_t x0, int ch, const vis_t *v)
{
    int32_t mode = ch ? lpg2_mode_i + LPG_VCA : lpg_mode_i, src = ch ? lpg2_src : lpg1_src;
    int32_t x = x0 + 4 + text_w(&ES_B12, "LPG 1") + 5, base = 4 + cap_h(&ES_B12);
    text_at(x0 + 4, 4, &ES_B12, ch ? "LPG 2" : "LPG 1", C_BLUE, 0);
    text_at(x, base - cap_h(&ES_R10), &ES_R10, ch ? "MOD" : "OSC", C_BLUE, 0);   /* its oscillator */
    text_at(x0 + 102, base - cap_h(&ES_B10), &ES_B10, LPG_NAME[mode], C_BLK, 2);
    text_at(x0 + 4, 18, &ES_B10, "SRC", C_BLUE, 0);
    text_at(x0 + LP_BAR_X, 18, &ES_B10, SRC_NAME[src], C_BLK, 0);
    text_at(x0 + 4, 31, &ES_B10, "CELL", C_BLUE, 0);
    lp_bar(x0 + LP_BAR_X, 31, lp_cell_w(ch ? v->cell2 : v->cell1));
    text_at(x0 + 4, 44, &ES_B10, "OUT", C_BLUE, 0);
    lp_bar(x0 + LP_BAR_X, 44, lp_db_w(ch ? v->pk2 : v->pk1));
}

static void lpg_box(uint32_t now, int all)
{
    vis_t v;
    uint32_t h = 2166136261u;
    vis_take(&v);
    h = sig_mix(h, lpg_mode_i);
    h = sig_mix(h, lpg2_mode_i);
    h = sig_mix(h, lpg1_src);
    h = sig_mix(h, lpg2_src);
    h = sig_mix(h, lp_cell_w(v.cell1));
    h = sig_mix(h, lp_cell_w(v.cell2));
    h = sig_mix(h, lp_db_w(v.pk1));
    h = sig_mix(h, lp_db_w(v.pk2));
    if (!all && (h == scr.box || now - scr.box_at < SCOPE_MS))
        return;
    scr.box = h;
    scr.box_at = now;
    cv_begin(SC_W, SC_H, C_ALU);
    lpg_half(2, 0, &v);
    cv_rect(SC_W / 2, 4, 1, SC_H - 8, O_GRID);
    lpg_half(SC_W / 2 + 2, 1, &v);
    box_frame();
    ui_blit(SC_X, SC_Y);
    scr.n_box++;
}

/* PULSER (its band red): the pulser as it runs, from the snapshot and its ring: the ramp over the last two periods and
 * a half or so (each column a group of blocks: the ramp's highest there), a red mark where it fired; beside it what it
 * is doing (OFF; IDLE, waiting for a trigger; RAMP, one cycle running; CYCLE), a lamp lit for 0.15 s at each firing and
 * the firings counted. Read only, as everything in the display: the knobs are below. */
#define PH_X 4                                /* the ramp's columns (one a point, the newest at the right) */
#define PH_Y0 49                              /* ramp 0, ramp 1 */
#define PH_Y1 12
#define LAMP_BLOCKS 26u                       /* a firing's lamp, blocks (0.15 s) */

static uint32_t ph_dec_for(void)              /* blocks a point: about two and a half periods across the ring */
{
    float blocks = (float)period_ms() * (44.1f / (float)APP_BLOCK);
    uint32_t d = (uint32_t)(2.5f * blocks / (float)PH_N) + 1u;
    return d > 4096u ? 4096u : d;
}

static const char *pulse_state(const vis_t *v)
{
    return v->pmode == EASEL_PULSER_OFF ? "OFF" : v->pmode == EASEL_PULSER_CYCLE ? "CYCLE" : v->pactive ? "RAMP" : "IDLE";
}

static void ro_jack(int32_t x, int32_t y)    /* an output's jack: neutral, not a knob's colour */
{
    cv_disk(x, y, 100, C_BLK);
    cv_disk(x, y, 56, C_KEY);
    cv_disk(x, y, 20, C_BLK);
}

static void pulse_box(uint32_t now, int all)
{
    static uint8_t pv_cv[PH_N], pv_fire[PH_N];   /* the ring as copied (ph_take): what is drawn */
    vis_t v;
    uint32_t h = 2166136261u, head, fill, i;
    char t[16];
    ph_dec_req = ph_dec_for();
    if (!ph_take(pv_cv, pv_fire, &fill, &head))
        return;                               /* (no whole copy this frame: the picture stays as it is) */
    vis_take(&v);
    {                                         /* the ring moving on changes the picture only while it shows a ramp */
        uint32_t k, live = 0;
        for (k = 0; k < fill && !live; k++)
            live = pv_cv[k] | pv_fire[k];
        h = sig_mix(h, live ? (int32_t)head : -1);
    }
    h = sig_mix(h, v.p_age < LAMP_BLOCKS);
    h = sig_mix(h, (int32_t)v.pmode * 2 + v.pactive);
    h = sig_mix(h, (int32_t)v.pcount);
    h = sig_mix(h, pul_on_clock() ? (int32_t)pul_div24() * 8 + pul_div + 1 : 0);
    if (!all && (h == scr.box || now - scr.box_at < SCOPE_MS))
        return;
    scr.box = h;
    scr.box_at = now;
    cv_begin(SC_W, SC_H, C_ALU);
    cv_rect(1, PH_Y1, PH_X + PH_N, 1, O_GRID);    /* the grid: ramp 1, a half */
    cv_rect(1, (PH_Y0 + PH_Y1) / 2, PH_X + PH_N, 1, O_GRID);
    {                                         /* the ramp, the oldest point at the left, an anti-aliased line */
        float pt = (float)PH_Y0, pb = (float)PH_Y0, qt = 0.0f, qb = 0.0f;
        int32_t x, x0 = PH_X + (int32_t)(PH_N - fill);
        for (x = PH_X; x <= PH_X + (int32_t)PH_N; x++) {
            float y = (float)PH_Y0;
            if (x < PH_X + (int32_t)PH_N && x >= x0) {
                uint32_t k = (uint32_t)(x - x0);      /* the copy's point, oldest first */
                y = (float)PH_Y0 - (float)pv_cv[k] * (1.0f / 255.0f) * (float)(PH_Y0 - PH_Y1);
                if (pv_fire[k])
                    cv_rect(x, 3, 1, 5, C_RED);   /* fired here */
            }
            if (x > PH_X) {
                float tt = pt, bb = pb;
                trace_span(&tt, &bb, qt, qb, x > PH_X + 1, y, y, x < PH_X + (int32_t)PH_N);
                trace_column(x - 1, tt, bb, C_BLUE);
            }
            qt = pt;
            qb = pb;
            pt = pb = y;
        }
    }
    if (pul_on_clock()) {                     /* on the master clock (task 07): what that changes, said under the ramp, on
                                               * a band of its own (its division is PERIOD's value) */
        static const char *const NOTE[4] = {"TRIG = CYCLE, PERIOD MOD OFF", "TRIG=CYCLE, PERIOD MOD OFF",
                                            "TRIG=CYCLE PERIOD MOD OFF", "TRIG=CYCLE, NO PERIOD MOD"};
        int32_t k = 0, y = SC_H - 2 - cap_h(&ES_R10) < PH_Y0 + 1 ? SC_H - 2 - cap_h(&ES_R10) : PH_Y0 + 1;
        while (k < 3 && text_w(&ES_R10, NOTE[k]) > (int32_t)PH_N - 2)
            k++;
        cv_rect(1, PH_Y0 + 1, PH_X + (int32_t)PH_N + 1, SC_H - 2 - PH_Y0, C_ALU);   /* (under the ramp's 0) */
        text_at(PH_X + 1, y, &ES_R10, NOTE[k], C_BLK, 0);
    }
    cv_rect(PH_X + PH_N + 3, 4, 1, SC_H - 8, O_GRID);   /* what it is doing */
    i = PH_X + PH_N + 9;
    cv_disk((int32_t)i + 4, 11, 64, C_BLK);
    cv_disk((int32_t)i + 4, 11, 36, v.p_age < LAMP_BLOCKS ? C_RED : C_ALU);
    text_at((int32_t)i + 12, 7, &ES_B10, "FIRE", C_BLUE, 0);
    text_at((int32_t)i, 22, &ES_B10, pulse_state(&v), C_BLK, 0);
    text_at((int32_t)i, 35, &ES_B10, "COUNT", C_BLUE, 0);
    int_text((int32_t)(v.pcount % 100000u), t);
    text_at((int32_t)i, 46, &ES_R10, t, C_BLK, 0);
    box_frame();
    ui_blit(SC_X, SC_Y);
    scr.n_box++;
}

/* SOURCE OF UNCERTAINTY (its band green): the four stored random values, as they are: each a bar of its held value
 * (outlined red for 0.15 s after a new draw), a black line at its smoothed copy (what the timbre takes), the value, and
 * its output's jack, under the knob of the same place. Read only. */
static void rnd_box(uint32_t now, int all)
{
    vis_t v;
    uint32_t h = 2166136261u, i;
    vis_take(&v);
    h = sig_mix(h, v.r_age < LAMP_BLOCKS);
    h = sig_mix(h, (int32_t)v.rcount);
    for (i = 0; i < EASEL_RND_N; i++) {
        h = sig_mix(h, (int32_t)(v.rv[i] * 34.0f));
        h = sig_mix(h, (int32_t)(v.rsm[i] * 34.0f));
    }
    if (!all && (h == scr.box || now - scr.box_at < SCOPE_MS))
        return;
    scr.box = h;
    scr.box_at = now;
    cv_begin(SC_W, SC_H, C_ALU);
    for (i = 0; i < EASEL_RND_N; i++) {
        int32_t c = 26 + 56 * (int32_t)i, bx = c - 18, top = 15, hgt = 36, f, sy;
        char t[12], d[4];
        uint16_t edge = v.r_age < LAMP_BLOCKS ? C_RED : C_BLUE;
        t[0] = 0;
        text_cat(t, "OUT ");
        d[0] = (char)('1' + i);
        d[1] = 0;
        text_cat(t, d);
        text_at(c, 3, &ES_B10, t, C_BLUE, 1);
        f = (int32_t)(fm_clampf(v.rv[i], 0.0f, 1.0f) * (float)(hgt - 2) + 0.5f);
        cv_rect(bx, top, 11, hgt, edge);      /* the held value, from the bottom */
        cv_rect(bx + 1, top + 1, 9, hgt - 2, C_ALU);
        cv_rect(bx + 1, top + hgt - 1 - f, 9, f, C_BLUE);
        sy = top + hgt - 1 - (int32_t)(fm_clampf(v.rsm[i], 0.0f, 1.0f) * (float)(hgt - 2) + 0.5f);
        cv_rect(bx - 2, sy, 15, 1, C_BLK);    /* the smoothed copy */
        fixed_text((int32_t)(fm_clampf(v.rv[i], 0.0f, 1.0f) * 100.0f + 0.5f), 100, t);
        text_at(c + 10, 17, &ES_B10, t, C_BLK, 1);
        ro_jack(c + 10, 41);
    }
    box_frame();
    ui_blit(SC_X, SC_Y);
    scr.n_box++;
}

/* FIVE STAGE SEQUENCER: the five stages as the knobs set them (STAGES: K1 the one edited, framed; K2 its value, K3 its
 * pulse; SEQ: K2 the length, the stages past it greyed) and where the sequencer really is, from the snapshot: the stage
 * it stands on, its number and its lamp red (a red ring: on stage 1 after a reset, not played yet), and the pulse it
 * sent, its square red for 0.15 s. Each stage: its number, a bar of its value, its pulse switch (filled: on), the value.
 * Read only: the knobs are below. */
static void seq_box(uint32_t now, int all)
{
    vis_t v;
    uint32_t h = 2166136261u;
    int32_t i, st, live;
    vis_take(&v);
    live = (v.valid & VIS_SEQ) != 0;          /* (none yet: the stages without where it is) */
    st = live ? (int32_t)v.sstage : -1;
    for (i = 0; i < (int32_t)EASEL_SEQ_STAGES; i++) {
        h = sig_mix(h, seq_val[i]);
        h = sig_mix(h, seq_pulse_on[i]);
    }
    h = sig_mix(h, seq_len);
    h = sig_mix(h, page == PAGE_STAGES ? seq_sel : -1);
    h = sig_mix(h, st * 2 + (live && v.sstarted));
    h = sig_mix(h, live && v.s_pls_age < LAMP_BLOCKS);
    if (!all && (h == scr.box || now - scr.box_at < SCOPE_MS))
        return;
    scr.box = h;
    scr.box_at = now;
    cv_begin(SC_W, SC_H, C_ALU);
    for (i = 0; i < (int32_t)EASEL_SEQ_STAGES; i++) {
        int32_t c = 30 + 40 * i, in = i < seq_len, f, on = i == st;
        uint16_t ink = in ? C_BLUE : O_GRID;
        char t[8];
        t[0] = (char)('1' + i);
        t[1] = 0;
        if (page == PAGE_STAGES && i == seq_sel) {   /* the stage K2 / K3 edit */
            cv_rect(c - 19, 1, 38, SC_H - 2, O_TICK);
            cv_rect(c - 18, 2, 36, SC_H - 4, C_ALU);
        }
        text_at(c, 3, &ES_B12, t, on && v.sstarted ? C_RED : ink, 1);
        f = (int32_t)(fm_clampf((float)seq_val[i] * 0.01f, 0.0f, 1.0f) * 20.0f + 0.5f);
        cv_rect(c - 7, 15, 15, 22, ink);      /* its value */
        cv_rect(c - 6, 16, 13, 20, C_ALU);
        cv_rect(c - 6, 16 + 20 - f, 13, f, ink);
        cv_rect(c + 10, 15, 5, 5, on && v.s_pls_age < LAMP_BLOCKS ? C_RED : ink);   /* its pulse switch */
        if (!seq_pulse_on[i] && !(on && v.s_pls_age < LAMP_BLOCKS))
            cv_rect(c + 11, 16, 3, 3, C_ALU);
        int_text(seq_val[i], t);
        text_at(c, 39, &ES_R10, t, in ? C_BLK : O_GRID, 1);
        cv_disk(c, 51, 49, C_BLK);            /* where it stands: red; a red ring, not played yet */
        cv_disk(c, 51, 25, on && v.sstarted ? C_RED : C_ALU);
        if (on && !v.sstarted) {
            cv_disk(c, 51, 49, C_RED);
            cv_disk(c, 51, 16, C_ALU);
        }
    }
    box_frame();
    ui_blit(SC_X, SC_Y);
    scr.n_box++;
}

/* SPRING REVERB: at the left the MODEL, a theoretical curve drawn light blue: the tail's level in dB against time,
 * from the knobs: it starts at the amount (REVERB) and falls 60 dB in the decay time (DECAY, the lows: solid, LO); the
 * highs fall sooner as DAMPING closes the springs' loop filter (dashed, HI: a one-pole at 10 kHz .. 1 kHz, 3 kHz taken,
 * a 34 ms loop: an estimate, not a measurement). At the right what the springs really do, from the snapshot: IN (the
 * mix into them) and WET (what they add: out - in, measured each block) as peak meters, -60 .. 0 dB of 0.5 (the mix's
 * most), and ON / OFF (the springs running). */
#define C_MODEL RGB(0x5F, 0x80, 0xA8)         /* the model's ink: a theory, lighter than what is measured */
#define RV_X0 6                               /* the model's columns, and dB 0 / -60 rows */
#define RV_X1 147
#define RV_Y0 9
#define RV_Y1 50

static float rvb_rt_hi(float decay, float damp)   /* the model's decay time of the highs (3 kHz), s */
{
    float fc = 10000.0f * fm_exp2f(-3.3219281f * fm_clampf(damp, 0.0f, 1.0f)), r = 3000.0f / fc;
    float lp_db = -3.0103f * fm_log2f(1.0f + r * r), a = -60.0f * 0.034f / decay;
    return decay * a / (a + lp_db);
}

static int32_t rv_db_y(float db) { return RV_Y0 + (int32_t)(-db * (float)(RV_Y1 - RV_Y0) / 60.0f + 0.5f); }

static int32_t rv_meter(float pk)             /* a peak on the meters: -60 .. 0 dB of 0.5, pixels of 30 */
{
    float db = pk > 1e-7f ? 6.0206f * fm_log2f(pk * 2.0f) : -120.0f;
    return (int32_t)(fm_clampf((db + 60.0f) / 60.0f, 0.0f, 1.0f) * 30.0f + 0.5f);
}

static void rvb_curve(float a0, float t60, float tmax, int dashed)   /* the model's level, a 1-pixel line */
{
    int32_t x;
    float pt = 0.0f, pb = 0.0f, qt = 0.0f, qb = 0.0f;
    for (x = RV_X0; x <= RV_X1 + 1; x++) {
        float t = (float)(x - RV_X0) / (float)(RV_X1 - RV_X0) * tmax, db = a0 - 60.0f * t / t60;
        float y = (float)RV_Y0 + (-db) * (float)(RV_Y1 - RV_Y0) / 60.0f;
        int end = db < -60.0f || x > RV_X1;
        if (x > RV_X0 && !(dashed && ((x - 1) / 3) % 2)) {
            float tt = pt, bb = pb;
            trace_span(&tt, &bb, qt, qb, x > RV_X0 + 1, y, y, !end);
            trace_column(x - 1, tt, bb, C_MODEL);
        }
        if (end)
            break;
        qt = pt;
        qb = pb;
        pt = pb = y;
    }
}

static void rvb_box(uint32_t now, int all)
{
    vis_t v;
    uint32_t h = 2166136261u;
    float amt = (float)rvb_amt * 0.01f, dec = (float)rvb_ms() * 0.001f, damp = (float)rvb_damp * 0.01f;
    int32_t live, md, mw;
    vis_take(&v);
    live = (v.valid & VIS_RVB) != 0;
    md = live ? rv_meter(v.rdry) : 0;
    mw = live ? rv_meter(v.rwet) : 0;
    h = sig_mix(h, rvb_amt);
    h = sig_mix(h, rvb_dec_i);
    h = sig_mix(h, rvb_damp);
    h = sig_mix(h, md);
    h = sig_mix(h, mw);
    h = sig_mix(h, live ? v.ractive : 2);
    if (!all && (h == scr.box || now - scr.box_at < SCOPE_MS))
        return;
    scr.box = h;
    scr.box_at = now;
    cv_begin(SC_W, SC_H, C_ALU);
    cv_rect(RV_X0, rv_db_y(-20.0f), RV_X1 - RV_X0 + 1, 1, O_GRID);   /* the grid: -20, -40 dB; the decay time */
    cv_rect(RV_X0, rv_db_y(-40.0f), RV_X1 - RV_X0 + 1, 1, O_GRID);
    cv_rect(RV_X0 + (int32_t)((float)(RV_X1 - RV_X0) / 1.25f), 4, 1, SC_H - 8, O_GRID);
    text_at(RV_X1, 3, &ES_R10, "MODEL", C_MODEL, 2);   /* theory: its own ink, a legend */
    cv_rect(RV_X1 - 44, 18, 8, 1, C_MODEL);
    text_at(RV_X1 - 33, 14, &ES_R10, "LO", C_MODEL, 0);
    cv_rect(RV_X1 - 17, 18, 3, 1, C_MODEL);
    cv_rect(RV_X1 - 11, 18, 3, 1, C_MODEL);
    text_at(RV_X1, 14, &ES_R10, "HI", C_MODEL, 2);
    if (amt > 0.0f) {
        float a0 = 6.0206f * fm_log2f(amt);
        rvb_curve(a0, dec, dec * 1.25f, 0);
        rvb_curve(a0, rvb_rt_hi(dec, damp), dec * 1.25f, 1);
    } else
        text_at((RV_X0 + RV_X1) / 2, 26, &ES_B10, "NO REVERB", C_MODEL, 1);
    cv_rect(RV_X1 + 5, 4, 1, SC_H - 8, O_GRID);   /* what it does: measured */
    {
        static const char *const NM[2] = {"IN", "WET"};
        int32_t k;
        for (k = 0; k < 2; k++) {
            int32_t c = RV_X1 + 20 + 30 * k, m = k ? mw : md;
            text_at(c, 3, &ES_B10, NM[k], C_BLUE, 1);
            cv_rect(c - 6, 13, 13, 32, C_BLUE);
            cv_rect(c - 5, 14, 11, 30, C_ALU);
            cv_rect(c - 5, 14 + 30 - m, 11, m, C_BLUE);
        }
        text_at(RV_X1 + 35, 49, &ES_B10, !live ? "" : v.ractive ? "ON" : "OFF", C_BLK, 1);
    }
    box_frame();
    ui_blit(SC_X, SC_Y);
    scr.n_box++;
}

/* MODULATION PATCH: the virtual patch field. The matrix's sixteen cords as the PATCH page holds them (pat_*: the table
 * the audio interrupt brings the matrix in line with at each block), from the nine sources' jacks (left) to the eight
 * destinations' (right). Nine names need nine rows that can be read: here the band and the display are one field,
 * 220 x 86 (rows 32..117); the module's name goes to the footer. Every cord a sagging cable in its source's colour
 * (THE CABLES, below), as strong as its depth (0 % faint, 100 % full), striped light when negative; switched off, or a
 * duplicate (its pair held by a lower slot: it adds nothing), dashed and faint. The cord in the slot ALGO picks over
 * them all, thicker: a dark sheath, its colour inside, its jacks ringed in its colour, the others dimmed, its two names
 * in black, a tag at its middle: its depth, OFF or DUP. An empty slot: EMPTY in the middle. A
 * jack with a cord in it shows the plug; a destination's face is a lamp: what the matrix sends it now (the engine's
 * snapshot, VIS_MX), red +, blue -, in 8 steps a side. The footer: the slot picked and the sixteen in a row (filled: on,
 * its polarity's colour; outlined: off or duplicate; faint: empty; the one picked framed). Read only: K1 SOURCE, K2
 * DEST, K3 DEPTH, K4 EMPTY / OFF / ON edit the cord below, as before.
 * Cost: the table copied once a frame (pf_take; the field, the footer and the knobs drawn from what the main loop holds
 * in that frame); the field whole only when the table or the slot changes (25 a second at most); while cords move (a
 * drop, a pull: half a second at most) only the rows they cover between the names, 25 times a second; otherwise only a
 * lamp that moved a step, its 11 x 11 pixels (the same drawing, clipped to them: the same pixels as a whole redraw).
 * All in the main loop, from fixed arrays; the audio interrupt does nothing for it. */
#define PF_X 10                               /* the field on the screen, and its size (its height: the view's) */
#define PF_Y 32
#define PF_W 220
#define PF_SJ 67                              /* the sources' jacks (column of their centres), names right-aligned to */
#define PF_SN 57
#define PF_DJ 153                             /* the destinations' jacks, names from */
#define PF_DN 162
#define PF_LAMP 8                             /* a lamp's steps a side */
#define PF_LB 5                               /* a lamp's box: its jack's centre +- 5 */
#define C_NEG RGB(0x2F, 0x6E, 0xBA)           /* a negative cord (the silkscreen's blue is lost in a black sheath) */
typedef struct {
    int8_t src[EASEL_MX_SLOTS], dst[EASEL_MX_SLOTS], depth[EASEL_MX_SLOTS];
    uint8_t state[EASEL_MX_SLOTS], dup[EASEL_MX_SLOTS];
    int32_t sel;
} pf_t;
static int32_t pf_ox;                         /* the field's column at the canvas's left (0, or a lamp's box) */
/* the field's height and its jacks' rows: the PATCH page's (86 rows, the knobs' sliders under it) or RANDOM PATCH's
 * (144: the cables the picture, a compact strip under it); the same drawing, the same cables, scaled in rows only */
typedef struct { int32_t h, sy0, ss, dy0, ds; } pf_geom_t;
static const pf_geom_t PF_G_EDIT = {86, 6, 9, 7, 10}, PF_G_RP = {144, 11, 15, 12, 17};
static const pf_geom_t *pf_g = &PF_G_EDIT;
#define PF_H (pf_g->h)

static int32_t pf_sy(int32_t s) { return pf_g->sy0 + pf_g->ss * s; }   /* a source's row (its jack's centre), in the
                                                                        * field */
static int32_t pf_dy(int32_t d) { return pf_g->dy0 + pf_g->ds * d; }   /* a destination's */
static int pf_live(const pf_t *p, int32_t i) { return p->state[i] == PAT_ON && !p->dup[i]; }   /* it adds */
static uint16_t pf_pol(int32_t depth) { return depth > 0 ? C_RED : depth < 0 ? C_NEG : C_BLK; }

static void pf_take(pf_t *p)                  /* the table, once, for the frame (RANDOM PATCH: no slot picked, -1) */
{
    int32_t i;
    p->sel = page == PAGE_RPATCH ? -1 : clamp(pat_sel, 0, (int32_t)EASEL_MX_SLOTS - 1);
    for (i = 0; i < (int32_t)EASEL_MX_SLOTS; i++) {
        p->src[i] = (int8_t)clamp(pat_src[i], 0, EASEL_MX_SRC_COUNT - 1);
        p->dst[i] = (int8_t)clamp(pat_dst[i], 0, EASEL_MX_DST_COUNT - 1);
        p->depth[i] = pat_depth[i];
        p->state[i] = pat_state[i] < PAT_STATES ? pat_state[i] : PAT_EMPTY;
    }
    for (i = 0; i < (int32_t)EASEL_MX_SLOTS; i++)
        p->dup[i] = (uint8_t)pat_is_dup(p->src, p->dst, p->state, i);
}

static void pf_depth_text(int32_t d, char *b)   /* +50%, -25%, 0% */
{
    b[0] = 0;
    if (d > 0)
        text_cat(b, "+");
    int_text(d, b + (d > 0));
    text_cat(b, "%");
}

static uint16_t rgb_mix(uint16_t a, uint16_t b, int32_t t)   /* a .. b, t / 256 */
{
    uint32_t u = (uint32_t)clamp(t, 0, 256), r, g, bl;
    r = ((uint32_t)(a >> 11) * (256u - u) + (uint32_t)(b >> 11) * u) >> 8;
    g = ((uint32_t)((a >> 5) & 63u) * (256u - u) + (uint32_t)((b >> 5) & 63u) * u) >> 8;
    bl = ((uint32_t)(a & 31u) * (256u - u) + (uint32_t)(b & 31u) * u) >> 8;
    return (uint16_t)(r << 11 | g << 5 | bl);
}

static void pf_col(int32_t x, float t, float b, uint16_t c, int32_t a)   /* trace_column's span, at a / 256 */
{
    int32_t r, r1 = (int32_t)b + 1;
    for (r = (int32_t)t; r <= r1; r++) {
        float cov = 1.0f + (b < (float)r ? b : (float)r) - (t > (float)r ? t : (float)r);
        if (cov > 0.0f)
            cv_mix(x - pf_ox, r, c, cov >= 1.0f ? a : (int32_t)(cov * (float)a));
    }
}

/* THE CABLES (the visual refinement): each cord a quadratic Bezier from its source's jack to its destination's, with a
 * natural sag (less when it falls steeply; a little more for each slot of four, so cords between the same jacks part),
 * kept inside the field and between the names. Its colour is its source's (MOD OSC blue, ENV red, PULSER yellow,
 * RANDOM 1..4 green, SEQ orange, PRESSURE black); its strength its depth; a negative one striped light; off or a
 * duplicate, dashed and faint. A soft shadow under each (two rows down, a pixel right). The plugs: a collar in the
 * cord's colour (a destination with several: the one on top). The cord ALGO picks: a thicker cable (a dark sheath, its
 * colour inside), its jacks ringed, the others dimmed while one is picked. A cord just made drops into place and swings
 * to rest (PF_DROP_MS, damped); one taken out pulls back to its source (PF_PULL_MS); then everything is still: nothing
 * moves, nothing is drawn, until the table changes. x(t) is linear in t (the control point at the middle column), so
 * each column holds one point of a cord: drawn column by column, only the columns on the canvas. */
#define PF_DROP_MS 420u
#define PF_PULL_MS 220u
#define PF_FLOOR (PF_H - 5)                   /* the lowest row a cord may reach */
static const uint16_t PF_SRC_C[EASEL_MX_SRC_COUNT] = {
    RGB(0x24, 0x5A, 0x98), RGB(0xBD, 0x24, 0x2B), RGB(0xD3, 0xA5, 0x1C), RGB(0x28, 0x7B, 0x49), RGB(0x28, 0x7B, 0x49),
    RGB(0x28, 0x7B, 0x49), RGB(0x28, 0x7B, 0x49), RGB(0xD6, 0x7C, 0x32), RGB(0x30, 0x32, 0x36)};
typedef struct { float x0, y0, x1, y1, yc; } pf_curve_t;

static float pf_cy(const pf_curve_t *c, float x, float *slope)   /* the curve's row at column x, and its slope */
{
    float t = (x - c->x0) / (c->x1 - c->x0), u = 1.0f - t;
    *slope = (2.0f * u * (c->yc - c->y0) + 2.0f * t * (c->y1 - c->yc)) / (c->x1 - c->x0);
    return u * u * c->y0 + 2.0f * t * u * c->yc + t * t * c->y1;
}

static float pf_low(float y0, float yc, float y1)   /* the curve's lowest point (its largest row) */
{
    float den = y0 - 2.0f * yc + y1, lo = y0 > y1 ? y0 : y1, t, u, y;
    if (den > -1e-6f && den < 1e-6f)          /* (a straight line) */
        return lo;
    t = (y0 - yc) / den;
    if (t <= 0.0f || t >= 1.0f)
        return lo;
    u = 1.0f - t;
    y = u * u * y0 + 2.0f * t * u * yc + t * t * y1;
    return y > lo ? y : lo;
}

/* slot k's cord from source s to destination d, its sag times m (1 at rest; 0 taut: a drop's start) */
static void pf_curve(int32_t k, int32_t s, int32_t d, float m, pf_curve_t *c)
{
    float dy, sag, mid, f = 1.0f;
    int it;
    c->x0 = (float)PF_SJ;
    c->x1 = (float)PF_DJ;
    c->y0 = (float)pf_sy(s);
    c->y1 = (float)pf_dy(d);
    dy = fm_fabsf(c->y1 - c->y0);
    sag = 11.0f - 0.1f * dy + 1.25f * (float)(k & 3);
    sag = (sag < 3.0f ? 3.0f : sag) * m;
    mid = 0.5f * (c->y0 + c->y1);
    for (it = 0; it < 8; it++) {              /* never below the field's floor: less sag where it would be */
        c->yc = mid + 2.0f * sag * f;
        if (pf_low(c->y0, c->yc, c->y1) <= (float)PF_FLOOR)
            break;
        f *= 0.7f;
    }
    if (it == 8)
        c->yc = mid;
}

/* a cord drawn from its source up to column xe (a cord pulled back: short of its destination), wpx wide, shifted dy
 * rows (its shadow); dash: 0 whole, 4 dashed (4 on, 4 off), 3 a stripe's dashes */
static void pf_bez(const pf_curve_t *c, float xe, float wpx, float dy, uint16_t col, int32_t a, int32_t dash)
{
    int32_t x, xa = pf_ox > (int32_t)c->x0 ? pf_ox : (int32_t)c->x0, xb = pf_ox + (int32_t)cv_w - 1;
    if ((float)xb > xe)
        xb = (int32_t)xe;
    for (x = xa; x <= xb; x++) {
        float m, y = pf_cy(c, (float)x, &m) + dy, h;
        if (dash && ((x - (int32_t)c->x0) / dash) & 1)
            continue;
        h = 0.5f * (wpx * fm_sqrtf(1.0f + m * m) - 1.0f);
        pf_col(x + (dy > 0.0f ? 1 : 0), y - h, y + h, col, a);
    }
}

/* one cord, at its look: live (sounding) or not, its depth, picked, dimmed (another is picked), alpha scale q / 256 */
static void pf_cable(const pf_curve_t *c, float xe, uint16_t col, int32_t depth, int live, int picked, int32_t q)
{
    int32_t a = live ? 120 + (depth < 0 ? -depth : depth) * 136 / 100 : 110;
    a = a * q / 256;
    if (picked) {
        pf_bez(c, xe, 4.0f, 2.0f, C_BLK, 46 * q / 256, 0);   /* the shadow, the sheath, the colour, the stripes */
        pf_bez(c, xe, 5.0f, 0.0f, C_BLK, 256 * q / 256, live ? 0 : 4);
        pf_bez(c, xe, 3.0f, 0.0f, live ? col : rgb_mix(col, O_LIGHT, 128), 256 * q / 256, live ? 0 : 4);
        if (depth < 0)
            pf_bez(c, xe, 1.0f, 0.0f, O_LIGHT, 200 * q / 256, 3);
        return;
    }
    pf_bez(c, xe, 2.0f, 2.0f, C_BLK, 34 * q / 256, live ? 0 : 4);
    pf_bez(c, xe, 2.0f, 0.0f, col, a, live ? 0 : 4);
    if (depth < 0 && live)
        pf_bez(c, xe, 1.0f, 0.0f, O_LIGHT, a * 150 / 256, 3);
}

static void pf_jack(int32_t cx, int32_t cy, int halo, uint16_t hc, uint16_t face, int plug, uint16_t pc)
{
    cx -= pf_ox;
    cv_disk(cx + 1, cy + 1, 49, rgb_mix(C_ALU, C_BLK, 70));   /* its shadow */
    if (halo) {                               /* the picked cord's ends: a ring in its colour, outlined */
        cv_disk(cx, cy, 144, C_BLK);
        cv_disk(cx, cy, 110, hc);
    }
    if (plug)                                 /* a plug in it: its collar in the cord's colour */
        cv_disk(cx, cy, 81, pc);
    cv_disk(cx, cy, 49, C_BLK);               /* the jack's nut, its face (a destination's: its lamp), the hole or the
                                               * plug's tip (its colour) */
    cv_disk(cx, cy, 25, face);
    cv_disk(cx, cy, plug ? 9 : 2, plug ? pc : C_BLK);
}

/* the cables' motion: each slot's drop (since t0) and the pull of the cord it held (since g0, from gsrc to gdst) */
static struct {
    uint32_t t0, g0;
    int8_t gsrc, gdst, gdep;
    uint8_t drop, pull, glive;
} pf_an[EASEL_MX_SLOTS];

static float pf_drop_m(uint32_t dt)           /* the sag's multiple dt ms into a drop: 0 taut, over and back, 1 */
{
    float t = (float)dt;
    if (dt >= PF_DROP_MS)
        return 1.0f;
    return 1.0f - fm_expf(-t * (1.0f / 85.0f)) * fm_cosf(t * (6.2831853f / 240.0f));
}

static void pf_render(int32_t ox, int32_t oy, int32_t w, int32_t h, const pf_t *p, const int8_t *lamp, uint32_t now)
{                                             /* the field's pixels ox..ox+w-1, oy..oy+h-1 onto the canvas */
    int32_t i, pass, sel = p->sel, has = sel >= 0 && p->state[sel] != PAT_EMPTY;   /* (sel -1: none picked) */
    int32_t ss = has ? p->src[sel] : 0, sd = has ? p->dst[sel] : 0;
    uint8_t s_in[EASEL_MX_SRC_COUNT], d_in[EASEL_MX_DST_COUNT];
    uint16_t d_col[EASEL_MX_DST_COUNT];
    uint16_t ring = PF_SRC_C[ss];
    pf_curve_t c, csel;
    cv_begin((uint32_t)w, (uint32_t)h, C_ALU);
    cv_oy = -oy;
    pf_ox = ox;
    for (i = 0; i < (int32_t)EASEL_MX_SRC_COUNT; i++)
        s_in[i] = 0;
    for (i = 0; i < (int32_t)EASEL_MX_DST_COUNT; i++) {
        d_in[i] = 0;
        d_col[i] = C_BLK;
    }
    for (i = 0; i < (int32_t)EASEL_MX_SLOTS; i++)   /* the cords being pulled out, under the rest, fading */
        if (pf_an[i].pull && now - pf_an[i].g0 < PF_PULL_MS) {
            float k = (float)(now - pf_an[i].g0) / (float)PF_PULL_MS, e = k * (2.0f - k);   /* (eased out) */
            pf_curve(i, pf_an[i].gsrc, pf_an[i].gdst, 1.0f - 0.6f * e, &c);
            pf_cable(&c, c.x0 + (c.x1 - c.x0) * (1.0f - e), PF_SRC_C[pf_an[i].gsrc], pf_an[i].gdep, pf_an[i].glive, 0,
                     (int32_t)(256.0f * (1.0f - e)));
            s_in[pf_an[i].gsrc] = 1;
        }
    for (pass = 0; pass < 2; pass++)          /* the other cords: the silent ones under the sounding ones */
        for (i = 0; i < (int32_t)EASEL_MX_SLOTS; i++) {
            if (p->state[i] == PAT_EMPTY)
                continue;
            if (!pass) {
                s_in[p->src[i]] = d_in[p->dst[i]] = 1;
                if (!pf_live(p, i))
                    d_col[p->dst[i]] = PF_SRC_C[p->src[i]];
            } else if (pf_live(p, i))
                d_col[p->dst[i]] = PF_SRC_C[p->src[i]];
            if (i == sel || pf_live(p, i) != pass)
                continue;
            pf_curve(i, p->src[i], p->dst[i], pf_an[i].drop ? pf_drop_m(now - pf_an[i].t0) : 1.0f, &c);
            pf_cable(&c, c.x1, PF_SRC_C[p->src[i]], p->depth[i], pass, 0, has ? 190 : 256);
        }
    if (has) {                                /* the one picked: a cable over them */
        pf_curve(sel, ss, sd, pf_an[sel].drop ? pf_drop_m(now - pf_an[sel].t0) : 1.0f, &csel);
        pf_cable(&csel, csel.x1, PF_SRC_C[ss], p->depth[sel], pf_live(p, sel), 1, 256);
        d_col[sd] = PF_SRC_C[ss];
    }
    for (i = 0; i < (int32_t)EASEL_MX_SRC_COUNT; i++)   /* the jacks over the cords' ends */
        pf_jack(PF_SJ, pf_sy(i), has && i == ss, ring, C_KEY, s_in[i], PF_SRC_C[i]);
    for (i = 0; i < (int32_t)EASEL_MX_DST_COUNT; i++) {
        int32_t l = lamp[i] < 0 ? -lamp[i] : lamp[i];
        uint16_t face = l ? rgb_mix(C_KEY, lamp[i] > 0 ? C_RED : C_NEG, 64 + l * 192 / PF_LAMP) : C_KEY;
        pf_jack(PF_DJ, pf_dy(i), has && i == sd, ring, face, d_in[i], d_col[i]);
    }
    if (ox < PF_SN + 1)                       /* the names (not in a lamp's box) */
        for (i = 0; i < (int32_t)EASEL_MX_SRC_COUNT; i++) {
            const felucca_font_t *f = has && i == ss ? &ES_B10 : &ES_R10;
            text_at(PF_SN - pf_ox, pf_sy(i) - cap_h(f) / 2, f, easel_mx_src_info((uint32_t)i)->name,
                    has && i == ss ? C_BLK : C_BLUE, 2);
        }
    if (ox + w > PF_DN)
        for (i = 0; i < (int32_t)EASEL_MX_DST_COUNT; i++) {
            const felucca_font_t *f = has && i == sd ? &ES_B10 : &ES_R10;
            text_at(PF_DN - pf_ox, pf_dy(i) - cap_h(f) / 2, f, easel_mx_dst_info((uint32_t)i)->name,
                    has && i == sd ? C_BLK : C_BLUE, 0);
        }
    if (sel >= 0) {                           /* the tag, at the picked cable's middle: its depth (OFF, DUP), or EMPTY */
        char t[24], n[12];
        int32_t cx = (PF_SJ + PF_DJ) / 2, cy, tw, th = cap_h(&ES_B10) + 6;
        cy = has ? (int32_t)(0.25f * (csel.y0 + 2.0f * csel.yc + csel.y1) + 0.5f) : PF_H / 2;
        cy = clamp(cy, th / 2 + 1, PF_H - 2 - th / 2);
        if (!has) {
            text_set(t, "SLOT ");
            int_text(sel + 1, n);
            text_cat(t, n);
            text_cat(t, " EMPTY");
        } else if (p->dup[sel])
            text_set(t, "DUP");
        else if (p->state[sel] == PAT_OFF)
            text_set(t, "OFF");
        else
            pf_depth_text(p->depth[sel], t);
        tw = text_w(&ES_B10, t) + 8;
        cv_rect(cx - tw / 2 - pf_ox, cy - th / 2, tw, th, has ? C_BLK : C_BLUE);
        cv_rect(cx - tw / 2 + 1 - pf_ox, cy - th / 2 + 1, tw - 2, th - 2, has ? O_LIGHT : C_ALU);
        text_at(cx - pf_ox, cy - th / 2 + 3, &ES_B10, t, has ? C_BLK : C_BLUE, 1);
    }
    cv_rect(-pf_ox, 0, PF_W, 1, C_BLUE);      /* the frame */
    cv_rect(-pf_ox, PF_H - 1, PF_W, 1, C_BLUE);
    cv_rect(-pf_ox, 0, 1, PF_H, C_BLUE);
    cv_rect(PF_W - 1 - pf_ox, 0, 1, PF_H, C_BLUE);
    cv_oy = 0;
    pf_ox = 0;
}

static void pf_static(void)                   /* a new page: the names over the knobs, the margins */
{
    pf_g = &PF_G_EDIT;                        /* (the PATCH page's field) */
    pnl_labels_draw();
    lcd_fill(0, PF_Y, PF_X, 120 - PF_Y, C_ALU);
    lcd_fill(PF_X + PF_W, PF_Y, 240 - PF_X - PF_W, 120 - PF_Y, C_ALU);
    lcd_fill(PF_X, PF_Y + PF_H, PF_W, 120 - PF_Y - PF_H, C_ALU);
    lcd_fill(0, O_COL_Y, O_COL_X, O_COL_H, C_ALU);
    lcd_fill(O_COL_X + 4 * O_COL_W, O_COL_Y, 240 - O_COL_X - 4 * O_COL_W, O_COL_H, C_ALU);
    scr.px += 2u * 10u * 88u + 220u * 2u + 2u * 8u * O_COL_H;
}

static void pf_footer(const pf_t *p, int all) /* rows 229..239: the module, the slot; the sixteen slots */
{
    char t[24], n[12], sig[40];
    int32_t i;
    text_set(t, p->sel < 0 ? "RANDOM PATCH" : "PATCH SLOT ");
    int_text(p->sel + 1, n);
    if (p->sel >= 0)
        text_cat(t, n);
    text_set(sig, "PF");                      /* its signature: each slot's look, the one picked */
    for (i = 0; i < (int32_t)EASEL_MX_SLOTS; i++) {
        char c[2] = {'e', 0};
        if (p->state[i] != PAT_EMPTY)
            c[0] = (char)(!pf_live(p, i) ? 'o' : p->depth[i] > 0 ? '+' : p->depth[i] < 0 ? '-' : '0');
        text_cat(sig, c);
    }
    text_cat(sig, n);
    if (!all && text_same(sig, scr.foot))
        return;
    text_set(scr.foot, sig);
    cv_begin(240, 11, C_ALU);
    cv_rect(10, 0, 220, 1, C_BLUE);
    text_at(10, 10 - cap_h(&ES_B10), &ES_B10, t, C_BLUE, 0);
    for (i = 0; i < (int32_t)EASEL_MX_SLOTS; i++) {
        int32_t x = 230 - 8 * (int32_t)EASEL_MX_SLOTS + 2 + 8 * i;
        if (i == p->sel) {                    /* the slot picked: framed */
            cv_rect(x - 2, 1, 10, 10, C_BLK);
            cv_rect(x - 1, 2, 8, 8, C_ALU);
        }
        if (p->state[i] == PAT_EMPTY) {       /* empty: faint; off / duplicate: outlined; on: filled */
            cv_rect(x, 3, 6, 6, O_TICK);
            cv_rect(x + 1, 4, 4, 4, C_ALU);
        } else if (!pf_live(p, i)) {
            cv_rect(x, 3, 6, 6, C_BLK);
            cv_rect(x + 1, 4, 4, 4, O_LIGHT);
        } else
            cv_rect(x, 3, 6, 6, pf_pol(p->depth[i]));
    }
    ui_blit(0, O_FOOT_Y);
}

/* the cords' motion: a slot's cord made (or moved to other jacks) drops; one taken out (or moved) pulls back. Found by
 * the table against the last frame's (pf_prev); a new page shows the field as it is, still */
static pf_t pf_prev;
static uint32_t pf_anim_at;                   /* when the moving cords were last drawn */
static uint8_t pf_moving;                     /* drawn moving last time: once more at rest */
static int pf_motion(const pf_t *p, uint32_t now, int all)   /* 1: something moves now */
{
    int32_t i, any = 0;
    for (i = 0; i < (int32_t)EASEL_MX_SLOTS; i++) {
        int was = pf_prev.state[i] != PAT_EMPTY, is = p->state[i] != PAT_EMPTY;
        int moved = was && is && (pf_prev.src[i] != p->src[i] || pf_prev.dst[i] != p->dst[i]);
        if (all) {
            pf_an[i].drop = pf_an[i].pull = 0;
        } else {
            if ((!was && is) || moved) {
                pf_an[i].drop = 1;
                pf_an[i].t0 = now;
            }
            if ((was && !is) || moved) {
                pf_an[i].pull = 1;
                pf_an[i].g0 = now;
                pf_an[i].gsrc = pf_prev.src[i];
                pf_an[i].gdst = pf_prev.dst[i];
                pf_an[i].gdep = pf_prev.depth[i];
                pf_an[i].glive = (uint8_t)pf_live(&pf_prev, i);
            }
        }
        if (pf_an[i].drop && now - pf_an[i].t0 >= PF_DROP_MS)
            pf_an[i].drop = 0;
        if (pf_an[i].pull && now - pf_an[i].g0 >= PF_PULL_MS)
            pf_an[i].pull = 0;
        any |= pf_an[i].drop | pf_an[i].pull;
    }
    pf_prev = *p;
    return any;
}

static void pf_span(int32_t k, int32_t s, int32_t d, int32_t *y0, int32_t *y1)   /* the rows a moving cord may cover */
{
    pf_curve_t c;
    int32_t lo, hi;
    pf_curve(k, s, d, 1.3f, &c);              /* (its swing's furthest: 1.3 times its sag at most) */
    lo = pf_sy(s) < pf_dy(d) ? pf_sy(s) : pf_dy(d);
    hi = (int32_t)pf_low(c.y0, c.yc, c.y1) + 1;
    *y0 = lo - 8 < *y0 ? lo - 8 : *y0;        /* (8: a ringed jack, the tag) */
    *y1 = hi + 8 > *y1 ? hi + 8 : *y1;
}

/* the field, each frame: the view's geometry; whole (in strips of 120 rows at most: the canvas) when a route, a state
 * or the slot picked changes, 25 a second at most; while cords move (a drop, a pull), or when only depths changed
 * (RANDOM PATCH's glides, K3: no route changed, nothing restarts) only the rows of the cords concerned, between the
 * names (the same drawing, clipped: the same pixels as a whole redraw), 25 a second at most; else a lamp's box */
static int8_t pf_dep[EASEL_MX_SLOTS];         /* each cord's depth as last drawn */
static void pf_rows_drawn(const pf_t *p, const int8_t *lamp, int32_t oy, int32_t hh)   /* what those rows now show */
{
    int32_t i;
    for (i = 0; i < (int32_t)EASEL_MX_SLOTS; i++)
        pf_dep[i] = p->depth[i];
    for (i = 0; i < (int32_t)EASEL_MX_DST_COUNT; i++)
        if (pf_dy(i) - PF_LB >= oy && pf_dy(i) + PF_LB < oy + hh)
            scr.pf_lamp[i] = lamp[i];
}
static void pf_box(uint32_t now, int all)
{
    pf_t p;
    vis_t v;
    int8_t lamp[EASEL_MX_DST_COUNT];
    uint32_t h = 2166136261u;
    int32_t i, moved = 0, moving, dep = 0;
    pf_g = page == PAGE_RPATCH ? &PF_G_RP : &PF_G_EDIT;
    pf_take(&p);
    vis_take(&v);
    for (i = 0; i < (int32_t)EASEL_MX_DST_COUNT; i++) {   /* the lamps: the snapshot's sums, in steps (none yet: dark) */
        float x = (v.valid & VIS_MX) ? fm_clampf(v.mxo[i], -1.0f, 1.0f) * (float)PF_LAMP : 0.0f;
        lamp[i] = (int8_t)(x < 0.0f ? x - 0.5f : x + 0.5f);
    }
    for (i = 0; i < (int32_t)EASEL_MX_SLOTS; i++) {   /* the routes, the states, the slot picked (not the depths) */
        h = sig_mix(h, p.state[i] == PAT_EMPTY ? -1 : p.src[i] | p.dst[i] << 4 | p.state[i] << 16);
        dep |= p.state[i] != PAT_EMPTY && p.depth[i] != pf_dep[i];
    }
    h = sig_mix(h, p.sel);
    if (all || h != scr.box) {                /* a route, a state or the slot changed: the field whole */
        int32_t oy;
        if (!all && now - scr.pf_at < SCOPE_MS)
            return;                           /* (soon: no lamp meanwhile, it would show the table ahead of the rest) */
        pf_moving = (uint8_t)pf_motion(&p, now, all);
        scr.box = h;
        scr.pf_at = scr.lamp_at = pf_anim_at = now;
        pf_footer(&p, all);                   /* (the footer with the field: they show one table) */
        for (oy = 0; oy < PF_H; oy += 120) {
            int32_t hh = PF_H - oy < 120 ? PF_H - oy : 120;
            pf_render(0, oy, PF_W, hh, &p, lamp, now);
            ui_blit(PF_X, PF_Y + (uint32_t)oy);
        }
        pf_rows_drawn(&p, lamp, 0, PF_H);
        scr.pf_px += PF_W * (uint32_t)PF_H;
        scr.n_pf++;
        scr.n_box++;
        return;
    }
    moving = pf_motion(&p, now, 0);
    if ((moving || pf_moving || dep) && now - pf_anim_at >= SCOPE_MS) {   /* cords moving (or just come to rest), or
                                                                         * depths changed: only the rows they cover */
        int32_t y0 = PF_H, y1 = -1, oy, hh, settle = !moving && pf_moving;
        for (i = 0; i < (int32_t)EASEL_MX_SLOTS; i++) {
            if (pf_an[i].drop || (settle && p.state[i] != PAT_EMPTY) ||
                (p.state[i] != PAT_EMPTY && p.depth[i] != pf_dep[i]))
                pf_span(i, p.src[i], p.dst[i], &y0, &y1);
            if (pf_an[i].pull || settle)
                pf_span(i, pf_an[i].gsrc, pf_an[i].gdst, &y0, &y1);
        }
        if (settle)                           /* (at rest: the whole field once, as a still page draws it) */
            y0 = 0, y1 = PF_H - 1;
        oy = clamp(y0, 0, PF_H - 1);
        hh = clamp(y1, 0, PF_H - 1) - oy + 1;
        pf_render(PF_SJ - 9, oy, PF_DJ - PF_SJ + 19, hh, &p, lamp, now);   /* (between the names: the jacks, the cords,
                                                                              * the tag) */
        ui_blit(PF_X + PF_SJ - 9, PF_Y + (uint32_t)oy);
        pf_footer(&p, 0);                     /* (a depth's sign: its slot's square) */
        pf_rows_drawn(&p, lamp, oy, hh);
        scr.pf_px += (PF_DJ - PF_SJ + 19) * (uint32_t)hh;
        scr.n_pfa++;
        pf_anim_at = now;
        pf_moving = (uint8_t)moving;
        return;
    }
    if (now - scr.lamp_at < SCOPE_MS)
        return;
    for (i = 0; i < (int32_t)EASEL_MX_DST_COUNT; i++) {   /* a lamp that moved: its box alone */
        if (lamp[i] == scr.pf_lamp[i])
            continue;
        pf_render(PF_DJ - PF_LB, pf_dy(i) - PF_LB, 2 * PF_LB + 1, 2 * PF_LB + 1, &p, lamp, now);
        ui_blit(PF_X + PF_DJ - PF_LB, PF_Y + (uint32_t)pf_dy(i) - PF_LB);
        scr.pf_lamp[i] = lamp[i];
        scr.pf_px += (2 * PF_LB + 1) * (2 * PF_LB + 1);
        scr.n_lamp++;
        moved = 1;
    }
    if (moved)
        scr.lamp_at = now;
}

/* RANDOM PATCH, the generative view of the patch field (EDIT, SELECT: the manual PATCH page and this one show the same
 * matrix, the same cables): the field taller (PF_G_RP: rows 32..175, the cables the picture), no cord picked (no slot
 * edited here: the cables as they are), and under it, in place of the sliders, a strip (rows 176..228): the profile
 * (ALGO) and the cords (HELD: the player's, left alone by EVOLVE); then the knobs, each its name over its value, in
 * line with the knobs below the screen: K1 GENERATE (down: RESTORE, a second turn: its question red), K2 INTENSITY,
 * K3 MUTATE (down: CLEAR, the same), K4 EVOLVE (ON red, OFF) and its RATE. Drawn when what it shows changes. */
#define RP_STRIP_Y 176
#define RP_STRIP_H 53
static void rp_static(void)                   /* a new page: the field's margins (the strip: rp_strip, whole) */
{
    lcd_fill(0, PF_Y, PF_X, RP_STRIP_Y - PF_Y, C_ALU);
    lcd_fill(PF_X + PF_W, PF_Y, 240 - PF_X - PF_W, RP_STRIP_Y - PF_Y, C_ALU);
    scr.px += 2u * 10u * (uint32_t)(RP_STRIP_Y - PF_Y);
}

static void rp_text(int32_t cx, int32_t y, const felucca_font_t *f, const char *t, uint16_t c)   /* centred on cx,
                                              * within the panel's margins (10..230) */
{
    int32_t w = text_w(f, t);
    cx = cx - w / 2 < 10 ? 10 + w / 2 : cx + (w + 1) / 2 > 230 ? 230 - (w + 1) / 2 : cx;
    text_at(cx, y, f, t, c, 1);
}

static void rp_strip(uint32_t now, int all)
{
    static char sig_was[64];
    char sig[64], t[24], d[12];
    int32_t armed = rp_armed(now), n = 0, held = 0, k;
    static const char *const NAME[4] = {"GENERATE", "INTENSITY", "MUTATE", "EVOLVE"};
    for (k = 0; k < (int32_t)EASEL_PR_CORDS; k++) {
        n += pat_state[k] != PAT_EMPTY;
        held += (int32_t)(rp_pin >> k & 1u) && pat_state[k] != PAT_EMPTY;
    }
    sig[0] = (char)('A' + rp_prof);
    sig[1] = (char)('A' + (armed ? rp_arm : 0));
    sig[2] = (char)('A' + rp_evolving);
    sig[3] = (char)('A' + rp_rate);
    sig[4] = (char)('A' + n);
    sig[5] = (char)('A' + held);
    sig[6] = (char)('A' + rp_have_back);
    int_text(rp_int, sig + 7);
    if (!all && text_same(sig, sig_was))
        return;
    text_set(sig_was, sig);
    cv_begin(240, RP_STRIP_H, C_ALU);
    cv_rect(10, 0, 220, 1, C_BLUE);
    text_at(10, 5 + cap_h(&ES_B12) - cap_h(&ES_R10), &ES_R10, "ALGO", O_TICK, 0);   /* the profile, ALGO's */
    text_at(14 + text_w(&ES_R10, "ALGO"), 5, &ES_B12, easel_rp_name(rp_prof), C_BLUE, 0);
    int_text(n, d);
    text_set(t, d);
    text_cat(t, n == 1 ? " CORD" : " CORDS");
    if (held) {
        int_text(held, d);
        text_cat(t, ", ");
        text_cat(t, d);
        text_cat(t, " HELD");
    }
    text_at(230, 5 + cap_h(&ES_B12) - cap_h(&ES_B10), &ES_B10, t, C_BLUE, 2);
    {                                         /* the names: each over its knob, a pair that would touch (5 pixels at
                                              * least between) spread apart, within the margins */
        int32_t x[4], w[4], pass, j;
        for (k = 0; k < 4; k++) {
            w[k] = text_w(&ES_R10, NAME[k]);
            x[k] = O_COL_X + O_COL_W * k + O_COL_W / 2 - w[k] / 2;
        }
        for (pass = 0; pass < 4; pass++) {
            for (j = 0; j < 3; j++) {
                int32_t over = x[j] + w[j] + 5 - x[j + 1];
                if (over > 0) {
                    x[j] -= over / 2;
                    x[j + 1] += over - over / 2;
                }
            }
            x[0] = x[0] < 10 ? 10 : x[0];
            x[3] = x[3] + w[3] > 230 ? 230 - w[3] : x[3];
        }
        for (k = 0; k < 4; k++)
            text_at(x[k], 20, &ES_R10, NAME[k], C_BLUE, 0);
    }
    for (k = 0; k < 4; k++) {                 /* the knobs' values, in line with their own below the screen */
        int32_t cx = O_COL_X + O_COL_W * k + O_COL_W / 2;
        const char *val, *sub = "";
        uint16_t vc = C_BLK;
        if (k == 0) {
            val = armed && rp_arm == RP_ARM_RESTORE ? "RESTORE?" : "TURN UP";
            vc = armed && rp_arm == RP_ARM_RESTORE ? C_RED : C_BLK;
            sub = rp_have_back ? "DN RESTORE" : "";
        } else if (k == 1) {
            int_text(rp_int, t);
            text_cat(t, "%");
            val = t;
        } else if (k == 2) {
            val = armed && rp_arm == RP_ARM_CLEAR ? "CLEAR?" : "TURN UP";
            vc = armed && rp_arm == RP_ARM_CLEAR ? C_RED : C_BLK;
            sub = "DN CLEAR";
        } else {
            val = rp_evolving ? "ON" : "OFF";
            vc = rp_evolving ? C_RED : C_BLK;
            int_text(rp_rate, d);
            text_set(t + 12, "RATE ");
            text_cat(t + 12, d);
            sub = t + 12;
        }
        rp_text(cx, 31, text_w(&ES_B12, val) <= O_COL_W - 2 ? &ES_B12 : &ES_B10, val, vc);
        if (sub[0])
            rp_text(cx, 44, &ES_R10, sub, k == 3 ? C_BLK : O_TICK);
    }
    ui_blit(0, RP_STRIP_Y);
    scr.px += 240u * RP_STRIP_H;
}

/* HOME, the performance screen (at boot, and from anywhere with HOME): the instrument at a glance and four knobs to play
 * it. The band (rows 32..51, hm_band): the preset in use, its bank, number and name, EDITED. The display
 * (10, 59, 220 x 59): five cells, what really happens, from the engine's snapshot (VIS_HOME: the pulser's lamp and
 * state; VIS_RND, VIS_SEQ, VIS_LPG as their own screens take them):
 *   PULSER   a lamp lit 0.15 s at each firing, its ramp (a bar), its state (OFF, IDLE, RAMP, CYCLE)
 *   RANDOM   the four held values (bars, outlined red 0.15 s after a draw), what draws them (KEYS, PULSE, BOTH, SEQ)
 *   SEQ      the stages' values (past the length: grey), the one it stands on red (outlined only: not played yet),
 *            what advances it (OFF, MANUAL, PULSE, KEYS, P+K)
 *   LPG 1, 2 the vactrol cell (how open: blue) and the channel's output (a peak meter, -48 .. 0 dB: black), the mode
 * K1..K4 the approved columns: the preset's four macros (TIMBRE, MOTION, RANDOM, SPACE: at first the fold, the
 * pulser's period (up: faster), random -> timbre, the reverb's amount; see the presets, above), each showing its first
 * target's real value in its unit, its cap the macro's position. Each cell drawn alone when what it shows
 * changes (25 a second at most, all from one copy of the snapshot); the band, the names, the footer with the page. */
#define HM_T 15                               /* a bar's top and bottom rows in the display */
#define HM_B 41
#define HM_IN (HM_B - HM_T - 1)               /* a bar's inner height: its fill 0 .. HM_IN */
#define HM_CELLS 5
static const uint8_t HM_X[HM_CELLS] = {0, 46, 96, 140, 180}, HM_W[HM_CELLS] = {46, 50, 44, 40, 40};
static const char *const HM_NAME[HM_CELLS] = {"PULSER", "RANDOM", "SEQ", "LPG 1", "LPG 2"};

static int32_t hm_fill(float x) { return (int32_t)(fm_clampf(x, 0.0f, 1.0f) * (float)HM_IN + 0.5f); }

static int32_t hm_db_fill(float pk)          /* a channel's peak: -48 .. 0 dB of its full level (0.25) */
{
    float db = pk > 1e-6f ? 6.0206f * fm_log2f(pk * 4.0f) : -120.0f;
    return hm_fill((db + 48.0f) / 48.0f);
}

static void hm_bar(int32_t x, int32_t w, int32_t f, uint16_t edge, uint16_t ink)   /* a bar, f rows lit from below */
{
    cv_rect(x, HM_T, w, HM_B - HM_T + 1, edge);
    cv_rect(x + 1, HM_T + 1, w - 2, HM_IN, C_ALU);
    cv_rect(x + 1, HM_B - f, w - 2, f, ink);
}

/* what cell c shows, as numbers (q), from the snapshot and the knobs: its signature, and all it draws from */
static uint32_t hm_state(int c, const vis_t *v, int32_t *q)
{
    uint32_t h = 2166136261u, i, n = 0;
    int32_t live;
    switch (c) {
    case 0:                                   /* PULSER: lamp, ramp, state */
        live = (v->valid & VIS_HOME) != 0;
        q[n++] = live && v->p_age < LAMP_BLOCKS;
        q[n++] = live && v->pmode != EASEL_PULSER_OFF ? hm_fill(v->pcv) : 0;
        q[n++] = !live ? -1 : v->pmode == EASEL_PULSER_OFF ? 0 : v->pmode == EASEL_PULSER_CYCLE ? 3 : v->pactive ? 2 : 1;
        break;
    case 1:                                   /* RANDOM: draw, the four values, the trigger */
        live = (v->valid & VIS_RND) != 0;
        q[n++] = live && v->r_age < LAMP_BLOCKS;
        for (i = 0; i < EASEL_RND_N; i++)
            q[n++] = live ? hm_fill(v->rv[i]) : 0;
        q[n++] = rnd_freeze ? TRIG_COUNT : rnd_trig_src;   /* (TRIG_COUNT: FROZEN) */
        break;
    case 2:                                   /* SEQ: where, played, the length, the values, the advance */
        live = (v->valid & VIS_SEQ) != 0;
        q[n++] = live ? (int32_t)v->sstage : -1;
        q[n++] = live && v->sstarted;
        q[n++] = seq_len;
        for (i = 0; i < EASEL_SEQ_STAGES; i++)
            q[n++] = hm_fill((float)seq_val[i] * 0.01f);
        q[n++] = seq_adv_i;
        break;
    default:                                  /* LPG 1, 2: cell, output, mode */
        live = (v->valid & VIS_LPG) != 0;
        q[n++] = live ? hm_fill(c == 3 ? v->cell1 : v->cell2) : 0;
        q[n++] = live ? hm_db_fill(c == 3 ? v->pk1 : v->pk2) : 0;
        q[n++] = c == 3 ? lpg_mode_i : lpg2_mode_i + LPG_VCA;
        break;
    }
    for (i = 0; i < n; i++)
        h = sig_mix(h, q[i]);
    return h;
}

static void hm_cell(int c, const int32_t *q)  /* cell c, from q (hm_state) */
{
    static const char *const PSTATE[4] = {"OFF", "IDLE", "RAMP", "CYCLE"};
    int32_t w = HM_W[c], cx = w / 2, i;
    const char *low = "";
    cv_begin((uint32_t)w, SC_H, C_ALU);
    cv_rect(0, 0, w, 1, C_BLUE);              /* the display's frame, this cell's part; the rule between cells */
    cv_rect(0, SC_H - 1, w, 1, C_BLUE);
    if (c == 0)
        cv_rect(0, 0, 1, SC_H, C_BLUE);
    else
        cv_rect(0, 4, 1, SC_H - 8, O_GRID);
    if (c == HM_CELLS - 1)
        cv_rect(w - 1, 0, 1, SC_H, C_BLUE);
    text_at(cx, 4, &ES_B10, HM_NAME[c], C_BLUE, 1);
    switch (c) {
    case 0:
        cv_disk(13, (HM_T + HM_B) / 2, 64, C_BLK);
        cv_disk(13, (HM_T + HM_B) / 2, 36, q[0] ? C_RED : C_ALU);
        hm_bar(26, 10, q[1], q[2] > 0 ? C_BLUE : O_GRID, C_BLUE);
        low = q[2] >= 0 ? PSTATE[q[2]] : "";
        break;
    case 1:
        for (i = 0; i < (int32_t)EASEL_RND_N; i++)
            hm_bar(8 + 9 * i, 7, q[1 + i], q[0] ? C_RED : C_BLUE, C_BLUE);
        low = q[5] >= TRIG_COUNT ? "FROZEN" : TRIG_NAME[clamp(q[5], 0, TRIG_COUNT - 1)];
        break;
    case 2:
        for (i = 0; i < (int32_t)EASEL_SEQ_STAGES; i++) {
            int on = i == q[0], in = i < q[2];
            hm_bar(4 + 8 * i, 6, q[3 + i], on ? C_RED : in ? C_BLUE : O_GRID, on && q[1] ? C_RED : in ? C_BLUE : O_GRID);
        }
        low = ADV_NAME[clamp(q[8], 0, ADV_COUNT - 1)];
        break;
    default:
        hm_bar(8, 10, q[0], C_BLUE, C_BLUE);  /* the cell */
        hm_bar(22, 10, q[1], C_BLUE, C_BLK);  /* the output */
        low = LPG_NAME[clamp(q[2], 0, LPG_MODES - 1)];
        break;
    }
    text_at(cx, 46, &ES_R10, low, C_BLK, 1);
    ui_blit(SC_X + HM_X[c], SC_Y);
    scr.hm_px += (uint32_t)w * SC_H;
    scr.n_hm++;
}

static void hm_box(uint32_t now, int all)
{
    vis_t v;
    int32_t q[HM_CELLS][12];
    uint32_t s[HM_CELLS];
    int c, drew = 0;
    vis_take(&v);                             /* one copy: every cell drawn this frame shows the same moment */
    for (c = 0; c < HM_CELLS; c++)
        s[c] = hm_state(c, &v, q[c]);
    if (!all && now - scr.hm_at < SCOPE_MS)
        return;
    for (c = 0; c < HM_CELLS; c++)
        if (all || s[c] != scr.hm_sig[c]) {
            scr.hm_sig[c] = s[c];
            hm_cell(c, q[c]);
            drew = 1;
        }
    if (drew)
        scr.hm_at = now;
}

static int32_t text_at_x(int32_t x, int32_t cap_y, const felucca_font_t *f, const char *s, uint16_t c)
{                                             /* text_at, left-aligned, giving its end */
    text_at(x, cap_y, f, s, c, 0);
    return x + text_w(f, s);
}

static void hm_static(void)                   /* a new page of HOME's: the names, the margins (the band: hm_band) */
{
    pnl_labels_draw();
    lcd_fill(0, 59, 10, 61, C_ALU);           /* the margins (as pnl_static) */
    lcd_fill(230, 59, 10, 61, C_ALU);
    lcd_fill(10, 118, 220, 2, C_ALU);
    lcd_fill(0, O_COL_Y, O_COL_X, O_COL_H, C_ALU);
    lcd_fill(O_COL_X + 4 * O_COL_W, O_COL_Y, 240 - O_COL_X - 4 * O_COL_W, O_COL_H, C_ALU);
    scr.px += 2u * 10u * 61u + 220u * 2u + 2u * 8u * O_COL_H;
}

/* the preset's band (rows 32..58, over HOME's four pages): its bank, its number and name, EDITED while its edits are not
 * saved; drawn when one of them changes */
static void hm_band(int all)
{
    char sig[48], n[12];
    int32_t x, room, cy14 = (20 - cap_h(&ES_B14)) / 2, cy10 = (20 - cap_h(&ES_B10)) / 2;
    const felucca_font_t *f = &ES_B14;
    text_set(sig, PK_NAME[pr_kind]);
    int_text(pr_num, n);
    text_cat(sig, n);
    text_cat(sig, pr_mod ? "*" : "|");
    text_cat(sig, pr_name);
    if (!all && text_same(sig, scr.band))
        return;
    text_set(scr.band, sig);
    cv_begin(240, 27, C_ALU);                 /* rows 32..58 */
    cv_rect(10, 0, 220, 20, C_BLUE);
    text_at(16, cy10, &ES_B10, PK_NAME[pr_kind], O_LIGHT, 0);
    cv_rect(74, 4, 1, 12, O_LIGHT);
    x = 82;
    if (pr_kind != PK_INIT) {
        n[0] = (char)('0' + (pr_num + 1) / 10);
        n[1] = (char)('0' + (pr_num + 1) % 10);
        n[2] = 0;
        x = text_at_x(x, cy14, &ES_B14, n, O_LIGHT) + 7;
    }
    room = 224 - x;
    if (pr_mod) {                             /* EDITED: a light tag at the right */
        int32_t w = text_w(&ES_B10, "EDITED") + 6;
        cv_rect(224 - w, 4, w, 12, O_LIGHT);
        text_at(224 - w / 2, cy10, &ES_B10, "EDITED", C_BLUE, 1);
        room -= w + 6;
    }
    if (text_w(f, pr_name) > room)
        f = text_w(&ES_B12, pr_name) <= room ? &ES_B12 : &ES_B10;
    text_at(x, (20 - cap_h(f)) / 2, f, pr_name, O_LIGHT, 0);
    ui_blit(0, 32);
}

/* SAVE AS: the action and where (TO / the slot, and what is there now), the name (the letter K3 changes underlined;
 * DELETE: the name as it is), what SAVE will do (red: a second SAVE does it). The pattern's: the slot, its LENGTH and
 * notes, and the pattern in use's */
static void ps_box(uint32_t now, int all)
{
    uint32_t h = 2166136261u, armed = (int32_t)(ps_confirm - now) > 0;
    int32_t i, x, ip = ps_ctx == PSC_PATTERN, st = ip ? pn_st[ps_to] : pr_ust[ps_to];
    int named = !ip && ps_act != PSA_DELETE;
    char t[40], n[EASEL_PR_NAME + 1];
    const char *tail;
    for (i = 0; i < (int32_t)EASEL_PR_NAME_MAX; i++)
        h = sig_mix(h, ps_name[i]);
    h = sig_mix(h, ps_to * 64 + ps_cur);
    h = sig_mix(h, st * 2 + (int32_t)armed);
    h = sig_mix(h, ps_ctx * 16 + ps_act * 4 + ps_links * 256);
    h = sig_mix(h, pr_link * 1024 + pn_cur * 8 + ip * (pn_edited() + 2 * (pat.n > 0) + 4 * pat.n + 1024 * pat.steps));
    if (!all && (h == scr.box || now - scr.box_at < SCOPE_MS))
        return;
    scr.box = h;
    scr.box_at = now;
    cv_begin(SC_W, SC_H, C_ALU);
    if (ip)
        pn_slot_name(ps_to, n);
    else {
        text_set(n, "U");
        int_text(ps_to + 1, t);
        text_cat(n, t);
    }
    text_set(t, ps_act == PSA_SAVE ? "TO " : ps_act == PSA_RENAME ? "RENAME " : "DELETE ");
    text_cat(t, n);
    x = text_at_x(6, 4, &ES_B10, t, C_BLUE);
    if (st == PS_OK) {
        if (ip) {
            ps_slot_text(ps_to, t);
            tail = t + 4;                     /* (past "P05 ") */
        } else
            tail = pr_uname[ps_to];
    } else
        tail = st == PS_BAD ? "DAMAGED" : "EMPTY";
    text_at(x + 8, 4, &ES_R10, tail, st == PS_OK ? C_BLK : st == PS_BAD ? C_RED : O_TICK, 0);
    cv_rect(6, 17, SC_W - 12, 22, O_LIGHT);
    cv_rect(6, 17, SC_W - 12, 1, C_BLUE);
    cv_rect(6, 38, SC_W - 12, 1, C_BLUE);
    if (ip && ps_act == PSA_DELETE)           /* DELETE: what the slot holds */
        text_at(12, 21, &ES_B14, st == PS_OK ? t : "", C_BLK, 0);
    else if (ip) {                            /* SAVE TO: the pattern in use (its slot, LENGTH, notes) */
        char m[12];
        pn_label(t);
        if (!t[0])
            text_set(t, "EMPTY");
        text_cat(t, "  ");
        int_text(pat.steps, m);
        text_cat(t, m);
        text_cat(t, " ST  ");
        int_text(pat.n, m);
        text_cat(t, m);
        text_cat(t, pat.n == 1 ? " NOTE" : " NOTES");
        text_at(12, 21, &ES_B14, t, C_BLK, 0);
    } else if (!named)                        /* DELETE: the name as it is */
        text_at(12, 21, &ES_B14, st == PS_OK ? pr_uname[ps_to] : "", C_BLK, 0);
    else {
        for (i = 0; i < (int32_t)EASEL_PR_NAME_MAX; i++)   /* the name, spaces kept up to the cursor */
            n[i] = ps_name[i] ? ps_name[i] : i <= ps_cur ? ' ' : 0;
        n[EASEL_PR_NAME_MAX] = 0;
        {
            char pre[EASEL_PR_NAME + 1], c[2] = {0, 0};
            int32_t cx;
            for (i = 0; i < ps_cur; i++)
                pre[i] = n[i];
            pre[ps_cur] = 0;
            cx = 12 + text_w(&ES_B14, pre);
            c[0] = n[ps_cur] && n[ps_cur] != ' ' ? n[ps_cur] : 'M';
            cv_rect(cx, 35, text_w(&ES_B14, c), 2, C_RED);   /* the letter K3 changes */
            text_at(12, 21, &ES_B14, n, C_BLK, 0);
        }
    }
    if (ps_act == PSA_DELETE)
        tail = !armed ? "SAVE DELETES IT" : ip && ps_links ? "PRESETS USE IT: SAVE AGAIN" : "DELETE IT? SAVE AGAIN";
    else if (ps_act == PSA_RENAME)
        tail = "SAVE RENAMES IT";
    else if (armed)
        tail = ip ? "ANOTHER PATTERN THERE: SAVE AGAIN" : "ANOTHER PRESET THERE: SAVE AGAIN";
    else if (ip && !pat.n)
        tail = "NO NOTES TO SAVE";
    else
        tail = "SAVE WRITES IT";
    text_set(t, tail);
    if (!ip && ps_act == PSA_SAVE && !armed && pr_link > 0) {   /* (with its pattern) */
        pn_slot_name(pr_link - 1, n);
        text_cat(t, ", WITH ");
        text_cat(t, n);
        if (text_w(&ES_B10, t) > SC_W - 8)
            text_set(t, tail);
    }
    text_at(SC_W / 2, 45, &ES_B10, t, armed || (ip && !pat.n && ps_act == PSA_SAVE) ? C_RED : C_BLUE, 1);
    box_frame();
    ui_blit(SC_X, SC_Y);
    scr.n_box++;
}

/* MACROS: the four macros as tabs (the one edited filled blue), then its four targets, one a row: the slot, the
 * target's name, its depth as a bipolar bar (red +, blue -, 30 pixels a side) and in %, and the target's value now
 * (as the engine has it, the macros included); the slot K3 / K4 edit framed */
static void pm_box(uint32_t now, int all)
{
    uint32_t h = 2166136261u;
    int32_t m, s;
    for (m = 0; m < (int32_t)MACROS; m++) {
        h = sig_mix(h, mac_pos[m]);
        for (s = 0; s < (int32_t)MSLOTS; s++)
            h = sig_mix(h, mac_as[m][s].target * 256 + mac_as[m][s].depth);
    }
    for (s = 0; s < (int32_t)MSLOTS; s++)     /* (the values shown move with the knobs elsewhere too) */
        if (mac_as[pm_mac][s].target)
            h = sig_mix(h, *PRM_T[mac_as[pm_mac][s].target - 1].v);
    h = sig_mix(h, pm_mac * 8 + pm_slot);
    if (!all && (h == scr.box || now - scr.box_at < SCOPE_MS))
        return;
    scr.box = h;
    scr.box_at = now;
    cv_begin(SC_W, SC_H, C_ALU);
    for (m = 0; m < (int32_t)MACROS; m++) {   /* the tabs */
        int32_t x0 = 2 + 54 * m, on = m == pm_mac;
        if (on)
            cv_rect(x0, 2, 52, 12, C_BLUE);
        text_at(x0 + 26, 4, &ES_B10, MACRO_NAME[m], on ? O_LIGHT : C_BLUE, 1);
    }
    cv_rect(2, 14, SC_W - 4, 1, C_BLUE);
    for (s = 0; s < (int32_t)MSLOTS; s++) {   /* the macro's targets */
        const easel_pr_assign_t *a = &mac_as[pm_mac][s];
        int32_t y = 17 + 10 * s, d = a->depth, w = (d < 0 ? -d : d) * 30 / 100;
        char t[12];
        if (s == pm_slot) {
            cv_rect(2, y - 1, SC_W - 4, 10, C_BLK);
            cv_rect(3, y, SC_W - 6, 8, O_LIGHT);
        }
        int_text(s + 1, t);
        text_at(10, y + 1, &ES_R10, t, C_BLUE, 2);
        text_at(16, y + 1, &ES_R10, a->target ? PRM_T[a->target - 1].name : "NONE", a->target ? C_BLK : O_TICK, 0);
        if (!a->target)
            continue;
        cv_rect(64, y + 4, 61, 1, O_GRID);    /* the depth: -100 .. +100 % */
        cv_rect(94, y + 1, 1, 7, C_BLUE);
        if (d > 0)
            cv_rect(95, y + 2, w ? w : 1, 5, C_RED);
        else if (d < 0)
            cv_rect(94 - (w ? w : 1), y + 2, w ? w : 1, 5, C_NEG);
        if (d > 0)
            text_set(t, "+");
        else
            t[0] = 0;
        {
            char n[8];
            int_text(d, n);
            text_cat(t, n);
            text_cat(t, "%");
        }
        text_at(162, y + 1, &ES_R10, t, C_BLK, 2);
        prm_text(a->target - 1, t);           /* its value now */
        text_at(214, y + 1, &ES_B10, t, C_BLUE, 2);
    }
    box_frame();
    ui_blit(SC_X, SC_Y);
    scr.n_box++;
}

/* EXPERIMENT: three panels. SNAPSHOT: a lamp (lit: one taken), EMPTY / STORED / = NOW (the sound is it), where it was
 * taken; MUTATE: the amount as a bar and a word (SUBTLE, MEDIUM, DEEP), the mutations since the snapshot; FREEZE: a
 * lamp (lit: on), ON / OFF, the four random values as they are (held still while on). A panel asking for its second
 * turn: framed red, TURN AGAIN */
static void ex_box(uint32_t now, int all)
{
    vis_t v;
    uint32_t h = 2166136261u, i;
    int32_t same = ex_same(), armed = ex_arm && (int32_t)(ex_arm_until - now) > 0, live, f[EASEL_RND_N];
    char t[24], n[12];
    vis_take(&v);
    live = (v.valid & VIS_RND) != 0;
    for (i = 0; i < EASEL_RND_N; i++) {
        f[i] = live ? (int32_t)(fm_clampf(v.rv[i], 0.0f, 1.0f) * 22.0f + 0.5f) : 0;
        h = sig_mix(h, f[i]);
    }
    h = sig_mix(h, ex_have * 4 + same * 2 + rnd_freeze);
    h = sig_mix(h, ex_amount * 1000 + ex_count);
    h = sig_mix(h, armed ? ex_arm : 0);
    h = sig_mix(h, ex_from_kind * 100 + ex_from_num);
    if (!all && (h == scr.box || now - scr.box_at < SCOPE_MS))
        return;
    scr.box = h;
    scr.box_at = now;
    cv_begin(SC_W, SC_H, C_ALU);
    cv_rect(72, 4, 1, SC_H - 8, O_GRID);
    cv_rect(148, 4, 1, SC_H - 8, O_GRID);
    if (armed) {                              /* the panel waiting for its second turn */
        int32_t x0 = ex_arm == EX_ARM_MUTATE ? 74 : 2, w = ex_arm == EX_ARM_MUTATE ? 72 : 69;
        cv_rect(x0, 2, w, SC_H - 4, C_RED);
        cv_rect(x0 + 1, 3, w - 2, SC_H - 6, C_ALU);
    }
    /* SNAPSHOT */
    text_at(36, 4, &ES_B10, "SNAPSHOT", C_BLUE, 1);
    cv_disk(13, 26, 64, C_BLK);
    cv_disk(13, 26, 36, ex_have ? C_BLUE : C_ALU);
    text_at(24, 20, &ES_B10, !ex_have ? "EMPTY" : same ? "= NOW" : "STORED", ex_have ? C_BLK : O_TICK, 0);
    if (ex_have) {
        text_set(t, "FROM ");
        if (ex_from_kind == PK_INIT)
            text_cat(t, "INIT");
        else {
            text_cat(t, ex_from_kind == PK_FACT ? "F" : "U");
            int_text(ex_from_num + 1, n);
            text_cat(t, n);
        }
        text_at(24, 32, &ES_R10, t, C_BLUE, 0);
    }
    text_at(36, 46, &ES_R10, armed && ex_arm != EX_ARM_MUTATE ? "TURN AGAIN" : ex_have && !same ? "DN RECALLS"
            : "UP TAKES", armed && ex_arm != EX_ARM_MUTATE ? C_RED : O_TICK, 1);   /* (what K1 does now) */
    /* MUTATE */
    text_at(110, 4, &ES_B10, "MUTATE", C_BLUE, 1);
    cv_rect(80, 17, 60, 8, C_BLUE);
    cv_rect(81, 18, 58, 6, C_ALU);
    cv_rect(81, 18, ex_amount * 58 / 100, 6, C_BLUE);
    int_text(ex_amount, t);
    text_cat(t, "% ");
    text_cat(t, ex_depth_name(ex_amount));
    text_at(110, 30, &ES_B10, t, C_BLK, 1);
    if (armed && ex_arm == EX_ARM_MUTATE)
        text_at(110, 46, &ES_R10, "NO SNAPSHOT", C_RED, 1);
    else {
        int_text(ex_count, n);
        text_set(t, "COUNT ");                /* (mutations since the snapshot) */
        text_cat(t, n);
        text_at(110, 46, &ES_R10, t, O_TICK, 1);
    }
    /* FREEZE */
    text_at(184, 4, &ES_B10, "FREEZE", C_BLUE, 1);
    cv_disk(161, 26, 64, C_BLK);
    cv_disk(161, 26, 36, rnd_freeze ? C_BLUE : C_ALU);
    text_at(172, 21, &ES_B12, rnd_freeze ? "ON" : "OFF", rnd_freeze ? C_BLK : O_TICK, 0);
    for (i = 0; i < EASEL_RND_N; i++) {       /* the held values (the UNCERTAINTY screen's bars, small) */
        int32_t x = 182 + 8 * (int32_t)i;
        cv_rect(x, 33, 6, 24, rnd_freeze ? C_BLUE : O_GRID);
        cv_rect(x + 1, 34, 4, 22, C_ALU);
        cv_rect(x + 1, 56 - f[i], 4, f[i], rnd_freeze ? C_BLUE : O_TICK);
    }
    box_frame();
    ui_blit(SC_X, SC_Y);
    scr.n_box++;
}

/* VOLTAGE ART: the instrument as a picture while the hands are off the panel (original concept sketches: the four designs, in
 * the panel's colours). Over the page, not instead of it: `page` stays what it was, every key, button and knob keeps
 * doing what it does there (the note plays, the knob moves its value) and, as it does, VOLTAGE ART goes and the page
 * comes back whole. Up after VA_IDLE_MS with no key, pressure, button or encoder (MIDI in is not the hands) and none
 * held; or now, by SETUP's PREVIEW. The screen: EASEL and VOLTAGE ART (rows 0..34), the plot (12, 35, 216 x 174: an
 * 8 x 8 grid), the caption (rows 209..239); the header and the caption drawn once, the plot in two bands of 87 rows
 * (the canvas: 18,792 px each) when its picture changes, VA_MS apart at least (15..17 a second). What it shows is the
 * engine's, each from what the audio interrupt hands over (copies only, nothing drawn there):
 *   OSCILLOSCOPE  the complex oscillator (blue) and the modulator's own signal (red, at 0.6 of its scale: under the
 *                 main trace), 2.5 of the main's cycles from its phase 0 (va_a / va_b: the VA capture)
 *   LISSAJOUS     the main (x) against the modulator (y), sample by sample, over two cycles of the slower: blue; the
 *                 two captures before it red and green (the phase's drift between captures), each axis to its own peak
 *   UNCERTAINTY   the Source of Uncertainty's last VA_NODES draws, each a node (its values 1 and 2 the place, 3 the size,
 *                 4 the colour), wired to a hub the matrix's sums move (PITCH across, TIMBRE up); the newest wires
 *                 darkest. No draw, no change (FREEZE: the picture stands)
 *   GENERATIVE    five closed curves, outer to inner: the pulser (black: its ramp the lobes' depth, each firing a turn
 *                 on), the sequencer (yellow: its length the lobes, its stage the turn, the stage's value the depth),
 *                 the random values (green: their smoothed copies), the envelope and LPG 1 (red: its level and the
 *                 cell), the oscillator (blue: the ratio the lobes, PM, fold and AM the depth; the matrix's PM sum the
 *                 turn); all breathing with the two channels' level. Still when the engine is still
 * No memory taken at run time (static buffers), nothing of it in the audio interrupt but the copies above. */
#define VA_IDLE_MS 30000u
#define VA_MS 60u                             /* 16.7 pictures a second at most (15 at 60 frames a second) */
#define VA_PX 12                              /* the plot on the screen */
#define VA_PY 35
#define VA_PW 216
#define VA_PH 174
#define VA_BAND 87                            /* rows a band */
static const char *const VA_CAPTION[VA_OFF] = {"COMPLEX SIGNAL MONITOR", "OSCILLATOR PHASE RELATIONSHIP",
                                               "SOURCE OF UNCERTAINTY", "GENERATIVE VOLTAGE STRUCTURES"};
static uint8_t va_on, va_mode_now, va_all;    /* up; the visualiser shown; the plot due whole (just up) */
static uint32_t va_mark, va_at, va_sig;       /* ui.acts when it came up; the plot's last draw, its signature */
static uint32_t va_frames, va_starts, va_px, va_evals;   /* (counted: the tests, the report) */
static int32_t va_by0, va_by1;                /* the band being drawn: plot rows by0 .. by1-1 */
static uint8_t va_hist[2][VA_N][2];           /* LISSAJOUS: the two captures before, as plot pixels */
static uint16_t va_hist_n[2];
static int16_t va_pts[VA_N][2];               /* the points of a trace, plot pixels x 4 */
static uint32_t va_pts_n;
static uint8_t va_nd[VA_NODES][4];            /* UNCERTAINTY: the draws, oldest first (a copy of the ring) */
static int32_t va_xw = VA_PW;                 /* the primitives' width (BOOT ART: the screen's) */
static uint32_t va_nd_n;

/* the primitives: in plot coordinates (pixels, floats), into the band on the canvas, anti-aliased as the oscillator's
 * picture is (by how much of a pixel the shape covers) */
static void va_seg(float x0, float y0, float x1, float y1, float w, uint16_t c, int32_t alpha)
{
    float hw = 0.5f * w, dx = x1 - x0, dy = y1 - y0, l2 = dx * dx + dy * dy, inv = l2 > 1e-6f ? 1.0f / l2 : 0.0f;
    float rin = hw - 0.5f, rout = hw + 0.5f, rin2 = rin > 0.0f ? rin * rin : 0.0f, rout2 = rout * rout;
    int32_t x, y, xa = (int32_t)((x0 < x1 ? x0 : x1) - rout), xb = (int32_t)((x0 > x1 ? x0 : x1) + rout) + 1;
    int32_t ya = (int32_t)((y0 < y1 ? y0 : y1) - rout), yb = (int32_t)((y0 > y1 ? y0 : y1) + rout) + 1;
    xa = xa < 0 ? 0 : xa;
    xb = xb > va_xw - 1 ? va_xw - 1 : xb;
    ya = ya < va_by0 ? va_by0 : ya;
    yb = yb > va_by1 - 1 ? va_by1 - 1 : yb;
    for (y = ya; y <= yb; y++) {
        int32_t ra = xa, rb = xb;
        if (dy > 0.5f || dy < -0.5f) {        /* this row: only where the stroke can be (the line's x here, +- the
                                               * half width across the slope; the row clamped to the segment's
                                               * rows, so the round ends are whole), not the whole box */
            float yc = (float)y < (y0 < y1 ? y0 : y1) ? (y0 < y1 ? y0 : y1)
                     : (float)y > (y0 > y1 ? y0 : y1) ? (y0 > y1 ? y0 : y1) : (float)y;
            float xc = x0 + (yc - y0) * dx / dy, hx = rout * fm_sqrtf(l2) / (dy > 0.0f ? dy : -dy) + 1.0f;
            int32_t a = (int32_t)(xc - hx) - 1, b = (int32_t)(xc + hx) + 1;
            ra = a > xa ? a : xa;
            rb = b < xb ? b : xb;
        }
        for (x = ra; x <= rb; x++) {
            float t = ((float)x - x0) * dx + ((float)y - y0) * dy, ex, ey, d2;
            t = t <= 0.0f ? 0.0f : t * inv >= 1.0f ? 1.0f : t * inv;
            ex = x0 + t * dx - (float)x;
            ey = y0 + t * dy - (float)y;
            d2 = ex * ex + ey * ey;
            va_evals++;
            if (d2 >= rout2)
                continue;
            if (d2 <= rin2)
                cv_mix(x, y, c, alpha);
            else
                cv_mix(x, y, c, (int32_t)((rout - fm_sqrtf(d2)) * (float)alpha));
        }
    }
}

static void va_dot(float cx, float cy, float r, uint16_t c)   /* a filled disc */
{
    float rout = r + 0.5f, rin = r - 0.5f;
    int32_t x, y, xa = (int32_t)(cx - rout), xb = (int32_t)(cx + rout) + 1, ya = (int32_t)(cy - rout), yb = (int32_t)(cy + rout) + 1;
    xa = xa < 0 ? 0 : xa;
    xb = xb > va_xw - 1 ? va_xw - 1 : xb;
    ya = ya < va_by0 ? va_by0 : ya;
    yb = yb > va_by1 - 1 ? va_by1 - 1 : yb;
    for (y = ya; y <= yb; y++)
        for (x = xa; x <= xb; x++) {
            float ex = (float)x - cx, ey = (float)y - cy, d2 = ex * ex + ey * ey;
            va_evals++;
            if (d2 >= rout * rout)
                continue;
            cv_mix(x, y, c, d2 <= rin * rin ? 256 : (int32_t)((rout - fm_sqrtf(d2)) * 256.0f));
        }
}

static void va_poly(uint32_t n, int closed, float w, uint16_t c, int32_t alpha)   /* va_pts[0..n-1] (x 4) */
{
    uint32_t i;
    for (i = 0; i + 1u < n + (closed ? 1u : 0u); i++) {
        const int16_t *p = va_pts[i], *q = va_pts[(i + 1u) % n];
        float ya = (float)p[1] * 0.25f, yb = (float)q[1] * 0.25f;
        if ((ya < (float)va_by0 - 3.0f && yb < (float)va_by0 - 3.0f) || (ya > (float)va_by1 + 3.0f && yb > (float)va_by1 + 3.0f))
            continue;                         /* (not in this band) */
        va_seg((float)p[0] * 0.25f, ya, (float)q[0] * 0.25f, yb, w, c, alpha);
    }
}

static void va_grid(void)                     /* the plot's 8 x 8 grid and its frame (in the reference's grey) */
{
    int32_t i;
    for (i = 0; i <= 8; i++) {
        cv_rect(i * (VA_PW - 1) / 8, va_by0, 1, va_by1 - va_by0, O_GRID);
        cv_rect(0, i * (VA_PH - 1) / 8, VA_PW, 1, O_GRID);
    }
}

static void va_pt(uint32_t i, float x, float y)   /* va_pts[i], clamped into the plot */
{
    x = x < 0.0f ? 0.0f : x > (float)(VA_PW - 1) ? (float)(VA_PW - 1) : x;
    y = y < 0.0f ? 0.0f : y > (float)(VA_PH - 1) ? (float)(VA_PH - 1) : y;
    va_pts[i][0] = (int16_t)(x * 4.0f + 0.5f);
    va_pts[i][1] = (int16_t)(y * 4.0f + 0.5f);
}

static uint32_t va_hash_pts(uint32_t h, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++)
        h = sig_mix(h, va_pts[i][0] * 4096 + va_pts[i][1]);
    return h;
}

/* OSCILLOSCOPE (v1.0, task 03): which samples: from the main's phase 0, va_cyc of its cycles (at least 96 samples).
 * Each of the plot's columns stands for the samples between it and the next: their lowest, highest and mean (as a
 * digital scope's peak detection), never one sample picked from them (a rich wave, decimated, aliases into a jagged
 * mass that is not the signal). Drawn: the span a light band (where the signal goes inside the column), the means the
 * line. Fewer cycles when the line turns more than about one column in three (va_cyc 2.5 -> 1.5 -> 1, back with room:
 * a hysteresis, from the last picture's turning points); the scale up to x2 for a quiet signal, never past the plot */
static float va_k0, va_step;
static float va_cyc = 2.5f, va_gain = 1.0f;   /* the main's cycles shown; the scale (1, 1.5, 2) */
static int16_t va_col[2][3][VA_PW];           /* each column's lowest, highest, mean (Q15): the main's, the modulator's */
static uint32_t va_turns;                     /* the main's turning points in the window shown (the last picture) */
static float va_win(float per) { return per * va_cyc < 96.0f ? 96.0f : per * va_cyc; }
static void va_scope_window(void)
{
    float per = va_inc0 ? 4294967296.0f / (float)va_inc0 : 0.0f, avail;
    va_k0 = per >= 2.0f && per <= 6000.0f ? (float)(0u - va_ph0) / (float)va_inc0 + 1.0f : 0.0f;
    avail = (float)(VA_N * va_dec) - va_k0 - 1.0f;
    va_step = (per >= 2.0f && per <= 6000.0f ? va_win(per) : avail) / (float)(VA_PW - 1);
    if (va_step * (float)(VA_PW - 1) > avail)
        va_step = avail / (float)(VA_PW - 1);
}

static float va_at_sample(const int16_t *s, float t)   /* the capture at sample t (interpolated between its points) */
{
    float f = t / (float)va_dec;
    uint32_t i = (uint32_t)f;
    if (i + 1u >= VA_N)
        return (float)s[VA_N - 1u] * (1.0f / 32767.0f);
    f -= (float)i;
    return ((float)s[i] + ((float)s[i + 1u] - (float)s[i]) * f) * (1.0f / 32767.0f);
}

static void va_scope_cols(int mod)            /* the columns' lowest, highest, mean, of the main (0) or the modulator */
{
    const int16_t *s = mod ? va_b : va_a;
    uint32_t x, i;
    int32_t dir = 0, last = 0, have = 0;
    if (!mod)
        va_turns = 0;
    for (x = 0; x < (uint32_t)VA_PW; x++) {
        float t0 = va_k0 + (float)x * va_step, t1 = t0 + va_step, a = va_at_sample(s, t0), lo = a, hi = a, sum = a;
        uint32_t n = 1, i0 = (uint32_t)(t0 / (float)va_dec) + 1u, i1 = (uint32_t)(t1 / (float)va_dec);
        for (i = i0; i <= i1 && i < VA_N; i++) {   /* every capture point inside the column */
            float v = (float)s[i] * (1.0f / 32767.0f);
            lo = v < lo ? v : lo;
            hi = v > hi ? v : hi;
            sum += v;
            n++;
            if (!mod) {                        /* its turning points (2 % of full scale at least: not the noise) */
                if (!have)
                    last = s[i], have = 1;
                else if (dir >= 0 && s[i] < last - 655)
                    va_turns += dir > 0, dir = -1, last = s[i];
                else if (dir <= 0 && s[i] > last + 655)
                    va_turns += dir < 0, dir = 1, last = s[i];
                else if ((dir > 0 && s[i] > last) || (dir < 0 && s[i] < last))
                    last = s[i];
            }
        }
        va_col[mod][0][x] = va_q15(lo);
        va_col[mod][1][x] = va_q15(hi);
        va_col[mod][2][x] = va_q15(sum / (float)n);
    }
}

static void va_scope_fit(void)                /* after the columns: the next window (cycles) and this picture's scale */
{
    int32_t x, pk = 1;
    float g;
    for (x = 0; x < VA_PW; x++) {
        int32_t a = va_col[0][0][x] < 0 ? -va_col[0][0][x] : va_col[0][0][x];
        int32_t b = va_col[0][1][x] < 0 ? -va_col[0][1][x] : va_col[0][1][x];
        pk = a > pk ? a : b > pk ? b : pk;
    }
    g = (float)pk * (1.0f / 32767.0f);
    if (g * va_gain > 0.97f)                  /* the scale: down at once past the plot, up only with room (x1.15) */
        va_gain = g * 1.5f <= 0.97f ? 1.5f : 1.0f;
    else if (va_gain < 2.0f && g * (va_gain == 1.0f ? 1.5f : 2.0f) * 1.15f <= 0.97f)
        va_gain = va_gain == 1.0f ? 1.5f : 2.0f;
    if (va_turns > 72u && va_cyc > 1.0f)      /* the next capture's window */
        va_cyc = va_cyc > 2.0f ? 1.5f : 1.0f;
    else if (va_turns < 26u && va_cyc < 2.5f)
        va_cyc = va_cyc < 1.25f ? 1.5f : 2.5f;
}

static float va_scope_y(int mod, int32_t q)   /* a Q15 value as a plot row (the modulator at 0.6 of the main's scale) */
{
    return (float)VA_PH * 0.5f - (float)q * (1.0f / 32767.0f) * (float)VA_PH * 0.42f * va_gain * (mod ? 0.6f : 1.0f);
}

static void va_scope_pts(int mod)             /* the means' line into va_pts */
{
    uint32_t x;
    for (x = 0; x < (uint32_t)VA_PW; x++)
        va_pt(x, (float)x, va_scope_y(mod, va_col[mod][2][x]));
    va_pts_n = VA_PW;
}

static void va_scope_band(int mod, uint16_t c, int32_t alpha)   /* the spans: each column from its lowest to its highest */
{
    int32_t x, y;
    for (x = 0; x < VA_PW; x++) {
        int32_t ya = (int32_t)va_scope_y(mod, va_col[mod][1][x]), yb = (int32_t)(va_scope_y(mod, va_col[mod][0][x]) + 0.999f);
        if (yb - ya < 2)                      /* (a span inside the line's own width: the line says it) */
            continue;
        ya = ya < va_by0 ? va_by0 : ya < 0 ? 0 : ya;
        yb = yb > va_by1 - 1 ? va_by1 - 1 : yb > VA_PH - 1 ? VA_PH - 1 : yb;
        for (y = ya; y <= yb; y++)
            cv_mix(x, y, c, alpha);
        va_evals += (uint32_t)(yb >= ya ? yb - ya + 1 : 0);
    }
}

/* LISSAJOUS (v1.0, task 03): the main (x) against the modulator (y), sample by sample, over two cycles of the slower,
 * but never more than VA_XY_FAST cycles of the faster (hundreds of a fast wave's cycles against a slow one's fill the
 * plot whole: a short stretch of the real path instead; its drift shows in the captures before). Each axis to its
 * own span about its own middle (a modulator held near one value: a line through the middle, not along an edge). The
 * denser the path (its length in pixels), the finer the line, the older points the fainter (a trace that fades, as
 * a scope's phosphor does), and no trails of the captures before when they would only add to the mass */
#define VA_XY_FAST 6.0f
static uint32_t va_xy_n = VA_N, va_xy_nreq = VA_N;   /* the points of the capture drawn; as asked with the capture */
static float va_xy_k = 1.0f;                  /* the window's share (1 .. 1/32): halved while the path is too long to read
                                              * (a rich main turns many times a cycle), doubled back with room; a
                                              * shorter window is also a finer capture (no aliasing of a decimated one) */
static float va_xy_len;                       /* the path's length (plot pixels) */
static float va_xy_r[2][2];                   /* each axis's range (Q15: lowest, highest), as the captures go */
static uint8_t va_xy_fresh = 1;               /* the next capture sets the ranges (VOLTAGE ART just up) */
static void va_xy_range(void)                 /* once a capture: each axis's range takes it in at once, and gives back
                                              * slowly what it no longer reaches (a shorter window than a slow
                                              * modulator's cycle: the figure moves through its whole swing, as the
                                              * signal does, instead of each stretch filling the plot alone) */
{
    uint32_t i, k, n = va_xy_n < 2u ? 2u : va_xy_n > VA_N ? VA_N : va_xy_n;
    for (k = 0; k < 2u; k++) {
        const int16_t *s = k ? va_b : va_a;
        float lo = 32767.0f, hi = -32767.0f;
        for (i = 0; i < n; i++) {
            lo = (float)s[i] < lo ? (float)s[i] : lo;
            hi = (float)s[i] > hi ? (float)s[i] : hi;
        }
        if (va_xy_fresh) {
            va_xy_r[k][0] = lo;
            va_xy_r[k][1] = hi;
        } else {
            va_xy_r[k][0] = lo < va_xy_r[k][0] ? lo : va_xy_r[k][0] + (lo - va_xy_r[k][0]) * 0.04f;
            va_xy_r[k][1] = hi > va_xy_r[k][1] ? hi : va_xy_r[k][1] + (hi - va_xy_r[k][1]) * 0.04f;
        }
    }
    va_xy_fresh = 0;
}
static void va_xy_pts(void)
{
    uint32_t i, n = va_xy_n < 2u ? 2u : va_xy_n > VA_N ? VA_N : va_xy_n;
    float ca = 0.5f * (va_xy_r[0][0] + va_xy_r[0][1]), ha = 0.5f * (va_xy_r[0][1] - va_xy_r[0][0]);
    float cb = 0.5f * (va_xy_r[1][0] + va_xy_r[1][1]), hb = 0.5f * (va_xy_r[1][1] - va_xy_r[1][0]);
    ha = ha < 3277.0f ? 3277.0f : ha;         /* (a span under 10 % of full scale is not stretched past it) */
    hb = hb < 3277.0f ? 3277.0f : hb;
    va_xy_len = 0.0f;
    for (i = 0; i < n; i++) {
        va_pt(i, (float)VA_PW * 0.5f + ((float)va_a[i] - ca) / ha * (float)VA_PW * 0.45f,
              (float)VA_PH * 0.5f - ((float)va_b[i] - cb) / hb * (float)VA_PH * 0.45f);
        if (i) {
            float dx = (float)(va_pts[i][0] - va_pts[i - 1u][0]) * 0.25f, dy = (float)(va_pts[i][1] - va_pts[i - 1u][1]) * 0.25f;
            va_xy_len += fm_sqrtf(dx * dx + dy * dy);
        }
    }
    va_pts_n = n;
}

static void va_poly_ramp(uint32_t n, float w, uint16_t c, int32_t a0, int32_t a1)   /* va_pts, older fainter */
{
    uint32_t i;
    for (i = 0; i + 1u < n; i++) {
        const int16_t *p = va_pts[i], *q = va_pts[i + 1u];
        float ya = (float)p[1] * 0.25f, yb = (float)q[1] * 0.25f;
        if ((ya < (float)va_by0 - 3.0f && yb < (float)va_by0 - 3.0f) || (ya > (float)va_by1 + 3.0f && yb > (float)va_by1 + 3.0f))
            continue;
        va_seg((float)p[0] * 0.25f, ya, (float)q[0] * 0.25f, yb, w, c, a0 + (a1 - a0) * (int32_t)i / (int32_t)(n - 1u));
    }
}

static const uint16_t VA_INK[5] = {C_BLUE, C_RED, C_GREEN, C_YEL, C_BLK};

/* GENERATIVE: curve k (0 outer .. 4 inner) from the engine's state as the snapshot and the knobs have it */
typedef struct { float r, a, b, rot; int32_t lobes; } va_layer_t;
static void va_art_layers(const vis_t *v, va_layer_t *L)
{
    float lvl = fm_clampf((v->pk1 + v->pk2) * 2.0f, 0.0f, 1.0f), br = 0.9f + 0.1f * lvl;
    int32_t st = (int32_t)v->sstage < (int32_t)EASEL_SEQ_STAGES ? (int32_t)v->sstage : 0;
    float ratio = (float)MOD_RATIO_X1000[clamp(mod_ratio_i, 0, MOD_RATIO_N - 1)] * 0.001f;
    L[0].r = 80.0f * br;                      /* the pulser */
    L[0].lobes = 5;
    L[0].a = 0.06f + 0.16f * fm_clampf(v->pcv, 0.0f, 1.0f);
    L[0].b = 0.04f;
    L[0].rot = (float)(v->pcount % 64u) * 0.098f;
    L[1].r = 67.0f * br;                      /* the sequencer */
    L[1].lobes = seq_len + 2;
    L[1].a = 0.05f + 0.2f * (float)seq_val[st] * 0.01f;
    L[1].b = 0.05f;
    L[1].rot = 6.2831853f * (float)st / (float)(seq_len > 0 ? seq_len : 1);
    L[2].r = 54.0f * br;                      /* the random values (smoothed) */
    L[2].lobes = 4 + (int32_t)(fm_clampf(v->rsm[0], 0.0f, 0.999f) * 4.0f);
    L[2].a = 0.05f + 0.25f * fm_clampf(v->rsm[1], 0.0f, 1.0f);
    L[2].b = 0.15f * fm_clampf(v->rsm[3], 0.0f, 1.0f);
    L[2].rot = 6.2831853f * fm_clampf(v->rsm[2], 0.0f, 1.0f);
    L[3].r = 41.0f * br;                      /* the envelope, LPG 1 */
    L[3].lobes = 6;
    L[3].a = 0.04f + 0.26f * fm_clampf(v->env, 0.0f, 1.0f) + 0.08f * fm_clampf(v->cell1, 0.0f, 1.0f);
    L[3].b = 0.05f;
    L[3].rot = 3.14159265f * fm_clampf(v->mxo[EASEL_MX_DST_TIMBRE], -1.0f, 1.0f);
    L[4].r = 28.0f * br;                      /* the oscillator */
    L[4].lobes = clamp((int32_t)(ratio * 2.0f + 0.5f) + 3, 3, 9);
    L[4].a = 0.05f + 0.3f * (float)pm_idx_q / (float)PM_IDX_MAX + 0.15f * (float)fold_pct * 0.01f;
    L[4].b = 0.15f * (float)am_pct * 0.01f;
    L[4].rot = 3.14159265f * fm_clampf(v->mxo[EASEL_MX_DST_PM], -1.0f, 1.0f);
}

#define VA_ART_PTS 96u
static void va_art_pts(const va_layer_t *l)   /* r(th) = R (1 + a sin(n th + rot) + b sin(2 n th - rot)) */
{
    uint32_t i;
    float R = l->r, reach = l->r * (1.0f + l->a + l->b), room = (float)VA_PH * 0.5f - 3.0f;
    if (reach > room)                         /* (inside the plot whole: never flattened against its edge) */
        R *= room / reach;
    for (i = 0; i < VA_ART_PTS; i++) {
        float th = 6.2831853f * (float)i / (float)VA_ART_PTS, n = (float)l->lobes;
        float r = R * (1.0f + l->a * fm_sinf(n * th + l->rot) + l->b * fm_sinf(2.0f * n * th - l->rot));
        va_pt(i, (float)VA_PW * 0.5f + r * fm_cosf(th), (float)VA_PH * 0.5f + r * fm_sinf(th));
    }
    va_pts_n = VA_ART_PTS;
}

/* UNCERTAINTY (v1.0, task 03): the draws (every one since the power came: the ring keeps the last VA_NODES, VOLTAGE
 * ART up or not), each a node where its values put it, wired to the hub the matrix's sums move. Between draws each
 * node moves on its own, slowly: a small orbit (its values its speed, phase and reach), breathing; a new draw grows in
 * (VA_GROW_MS): only a draw makes a node. The motion's reach follows the sound (the channels' level); FREEZE stops it
 * (the values held: the picture stands). Round the hub, always: the four outputs' values held now, OUT 1..4 as rings
 * (blue, red, green, yellow), each as far out as its value, turning slowly: the picture before any draw (real values;
 * nothing invented), moved by each draw */
#define VA_GROW_MS 350u
static uint32_t va_born[VA_NODES], va_seen;   /* when each draw (by its number, mod VA_NODES) came; draws seen */
static uint32_t va_vt, va_vt_at;              /* the motion's own clock (ms; still while frozen); its last frame */
static uint32_t va_nd_base;                   /* va_nd[0]'s draw number */
static float va_lvl;                          /* the channels' level the motion follows (held while frozen) */
static void va_rnd_clock(uint32_t now, int old)   /* each picture: the clock; the new draws' times (old: long ago) */
{
    uint32_t d = now - va_vt_at;
    va_vt_at = now;
    if (!rnd_freeze && !old)
        va_vt += d > 200u ? 200u : d;
    if (va_node_n - va_seen > VA_NODES)
        va_seen = va_node_n - VA_NODES;
    for (; va_seen != va_node_n; va_seen++)
        va_born[va_seen % VA_NODES] = old ? now - VA_GROW_MS : now;
}
static void va_rnd_node(const uint8_t *d, uint32_t born, float lvl, uint32_t now, float *x, float *y, float *r, float *g)
{
    float t = (float)va_vt * 0.001f, ph = (float)d[0] * 0.0247f + (float)d[3] * 0.0113f + (float)d[2] * 0.0071f;
    float w = 0.35f + (float)d[1] * (0.5f / 255.0f), reach = (1.5f + 3.5f * lvl) * (0.6f + (float)d[2] * (0.4f / 255.0f));
    uint32_t age = now - born;
    *x = 14.0f + (float)d[0] * (float)(VA_PW - 28) / 255.0f + reach * fm_sinf(w * t + ph);
    *y = 14.0f + (float)d[1] * (float)(VA_PH - 28) / 255.0f + reach * fm_cosf(0.81f * w * t + 1.3f * ph);
    *r = (3.0f + (float)d[2] * 6.0f / 255.0f) * (1.0f + 0.07f * fm_sinf(1.3f * w * t + 2.0f * ph));
    *g = age >= VA_GROW_MS ? 1.0f : (float)age / (float)VA_GROW_MS;
    *g = *g * (2.0f - *g);                    /* (eased: quick, then settling) */
}

static int va_take_nodes(void)                /* the draws' ring, oldest first, into va_nd (1: a whole copy) */
{
    uint32_t tries, s, n, k;
    for (tries = 0; tries < 4u; tries++) {
        s = va_nseq;
        SC_FENCE();
        n = va_node_n;
        for (k = 0; k < VA_NODES && k < n; k++) {
            const uint8_t *d = va_node[(n - (n < VA_NODES ? n : VA_NODES) + k) % VA_NODES];
            va_nd[k][0] = d[0], va_nd[k][1] = d[1], va_nd[k][2] = d[2], va_nd[k][3] = d[3];
        }
        SC_FENCE();
        if (!(s & 1u) && s == va_nseq) {
            va_nd_n = n < VA_NODES ? n : VA_NODES;
            va_nd_base = n - va_nd_n;
            return 1;
        }
    }
    return 0;
}

/* one band of the plot, mode m, from what was gathered (vis: the snapshot) */
static void va_band(uint32_t m, const vis_t *v, int32_t by0)
{
    uint32_t i;
    va_by0 = by0;
    va_by1 = by0 + VA_BAND;
    cv_begin(VA_PW, VA_BAND, C_ALU);
    cv_oy = -by0;
    va_grid();
    if (m == VA_SCOPE) {                      /* the modulator under the main; each a band (its columns' spans) and
                                              * a line (their means), finer when the main turns often */
        float w = va_turns > 40u ? 1.6f : 2.4f;
        va_scope_band(1, C_RED, 56);
        va_scope_pts(1);
        va_poly(va_pts_n, 0, w, C_RED, 256);
        va_scope_band(0, C_BLUE, 84);
        va_scope_pts(0);
        va_poly(va_pts_n, 0, w, C_BLUE, 256);
    } else if (m == VA_XY) {
        int32_t k, mid = va_xy_len > 1200.0f, dense = va_xy_len > 3000.0f;
        for (k = 0; k < 2 && !dense; k++) {   /* the captures before: green (older), red; every other point (a faint
                                              * trail: half the segments, half the cost); none on a dense path */
            for (i = 0; 2u * i < va_hist_n[k]; i++) {
                va_pts[i][0] = (int16_t)(va_hist[k][2u * i][0] * 4);
                va_pts[i][1] = (int16_t)(va_hist[k][2u * i][1] * 4);
            }
            va_poly(i, 0, mid ? 1.0f : 1.4f, k ? C_RED : C_GREEN, mid ? 100 : 150);
        }
        va_xy_pts();
        if (!mid)
            va_poly(va_pts_n, 0, 2.0f, C_BLUE, 256);
        else
            va_poly_ramp(va_pts_n, dense ? 1.0f : 1.5f, C_BLUE, dense ? 60 : 110, dense ? 230 : 256);
    } else if (m == VA_RANDOM) {
        float hx = (float)VA_PW * 0.5f + fm_clampf(v->mxo[EASEL_MX_DST_PITCH], -1.0f, 1.0f) * (float)VA_PW * 0.3f;
        float hy = (float)VA_PH * 0.5f - fm_clampf(v->mxo[EASEL_MX_DST_TIMBRE], -1.0f, 1.0f) * (float)VA_PH * 0.3f;
        float lvl = va_lvl, x, y, r, g;
        uint32_t now = va_vt_at;
        for (i = 0; i < 4u; i++) {            /* the four outputs held now (OUT 1..4: blue, red, green, yellow), rings
                                              * round the hub, each as far as its value, slowly round it */
            float a = (float)va_vt * 0.00025f + 1.5707963f * (float)i + 0.7853982f;
            float rr = 12.0f + fm_clampf(v->rv[i], 0.0f, 1.0f) * 58.0f;
            x = hx + rr * fm_cosf(a);
            y = hy + rr * fm_sinf(a) * 0.85f;
            va_seg(hx, hy, x, y, 1.0f, VA_INK[i], 110);
            va_dot(x, y, 4.4f, VA_INK[i]);
            va_dot(x, y, 2.6f, C_ALU);
        }
        for (i = 0; i < va_nd_n; i++) {       /* the wires, the newest darkest */
            va_rnd_node(va_nd[i], va_born[(va_nd_base + i) % VA_NODES], lvl, now, &x, &y, &r, &g);
            va_seg(hx, hy, x, y, 1.2f, O_TICK, (int32_t)((float)(90 + (int32_t)(166u * (i + 1u) / va_nd_n)) * g));
        }
        for (i = 0; i < va_nd_n; i++) {       /* the nodes: a dark rim, the colour */
            va_rnd_node(va_nd[i], va_born[(va_nd_base + i) % VA_NODES], lvl, now, &x, &y, &r, &g);
            va_dot(x, y, (r + 1.0f) * g, C_BLK);
            va_dot(x, y, r * g, VA_INK[va_nd[i][3] * 5u / 256u]);
        }
        va_dot(hx, hy, 2.0f, C_BLUE);         /* the hub */
    } else {
        static const uint16_t INK[5] = {C_BLK, C_YEL, C_GREEN, C_RED, C_BLUE};
        va_layer_t L[5];
        va_art_layers(v, L);
        for (i = 0; i < 5u; i++) {
            va_art_pts(&L[i]);
            va_poly(va_pts_n, 1, 2.2f, INK[i], 256);
        }
    }
    cv_oy = 0;
    ui_blit(VA_PX, (uint32_t)(VA_PY + by0));
    va_px += VA_PW * VA_BAND;
}

static void va_static(uint32_t m)             /* the header, the margins, the caption: once */
{
    cv_begin(240, VA_PY, C_ALU);
    brand_at(12, 9, &ES_B21);
    text_at(228, 13, &ES_R14, "VOLTAGE ART", C_BLUE, 2);
    ui_blit(0, 0);
    lcd_fill(0, VA_PY, VA_PX, VA_PH, C_ALU);
    lcd_fill(VA_PX + VA_PW, VA_PY, 240 - VA_PX - VA_PW, VA_PH, C_ALU);
    cv_begin(240, 240 - VA_PY - VA_PH, C_ALU);
    text_at(120, 12, &ES_B10, VA_CAPTION[m], C_BLUE, 1);
    ui_blit(0, VA_PY + VA_PH);
    va_px += 240u * VA_PY + 2u * 12u * VA_PH + 240u * (240u - VA_PY - VA_PH);
}

static uint32_t va_dec_for(uint32_t m)        /* the capture's samples a point */
{
    float main = cur_hz > 8.0f ? cur_hz : 8.0f, mod = easel_cx_mod_hz(&osc), slow, per;
    uint32_t d;
    if (m == VA_SCOPE) {                      /* a cycle to find phase 0, then va_cyc of them */
        per = 44100.0f / main;
        d = (uint32_t)((per + va_win(per)) / (float)VA_N) + 1u;
    } else {                                  /* two cycles of the slower, VA_XY_FAST of the faster at most */
        float fast = mod > main ? mod : main, w;
        slow = mod > 1.0f && mod < main ? mod : main;
        w = 2.0f * 44100.0f / slow;
        w = w < VA_XY_FAST * 44100.0f / fast ? w : VA_XY_FAST * 44100.0f / fast;
        w *= va_xy_k;
        w = w < 64.0f ? 64.0f : w;
        d = (uint32_t)(w / (float)VA_N) + 1u;
        d = d > 64u ? 64u : d;
        va_xy_nreq = (uint32_t)(w / (float)d) + 1u;
        va_xy_nreq = va_xy_nreq < 32u ? 32u : va_xy_nreq > VA_N ? VA_N : va_xy_nreq;
    }
    return d > 64u ? 64u : d;
}

/* main loop, VOLTAGE ART up: the plot when its picture changed, VA_MS apart at least */
static void va_screen(uint32_t now)
{
    uint32_t m = set.va < VA_OFF ? set.va : VA_SCOPE, h = 2166136261u, i;
    vis_t v;
    int ready = 0;
    if (va_all)
        va_static(m);
    vis_take(&v);
    if (m == VA_SCOPE || m == VA_XY) {
        ready = va_state == VA_READY;
        if (va_state == VA_IDLE) {            /* the next capture: it fills while the picture waits its turn */
            va_dec_req = va_dec_for(m);
            SC_FENCE();
            va_state = VA_REQ;
        }
        if (!ready || (!va_all && now - va_at < VA_MS))
            return;
        SC_FENCE();
        if (m == VA_SCOPE) {
            va_scope_window();
            va_scope_cols(0);
            va_scope_cols(1);
            va_scope_fit();
            for (i = 0; i < 2u; i++) {
                va_scope_pts((int)i);
                h = va_hash_pts(h, va_pts_n);
            }
            h = sig_mix(h, (int32_t)(va_gain * 8.0f));
        } else {
            va_xy_n = va_xy_nreq;
            va_xy_range();
            va_xy_pts();
            h = va_hash_pts(h, va_pts_n);
            if (va_xy_len > 3000.0f && va_xy_k > 0.04f)   /* the next capture's window (a hysteresis: 3000 / 1100) */
                va_xy_k *= 0.5f;
            else if (va_xy_len < 1100.0f && va_xy_k < 1.0f)
                va_xy_k *= 2.0f;
        }
    } else {
        if (!va_all && now - va_at < VA_MS)
            return;
        if (m == VA_RANDOM) {
            if (!va_take_nodes())
                return;                       /* (no whole copy this frame) */
            va_rnd_clock(now, 0);
            if (!rnd_freeze)
                va_lvl = fm_clampf((v.pk1 + v.pk2) * 2.0f, 0.0f, 1.0f);
            h = sig_mix(h, (int32_t)(va_vt / VA_MS));   /* (moving: a picture each VA_MS; frozen, only new values) */
            h = sig_mix(h, (int32_t)(now - va_born[(va_node_n - 1u) % VA_NODES] < VA_GROW_MS ? now / VA_MS : 0u));
            h = sig_mix(h, (int32_t)va_node_n);
            for (i = 0; i < 4u; i++)
                h = sig_mix(h, (int32_t)(v.rv[i] * 255.0f));
            h = sig_mix(h, (int32_t)(va_lvl * 64.0f));
            h = sig_mix(h, (int32_t)(v.mxo[EASEL_MX_DST_PITCH] * 200.0f));
            h = sig_mix(h, (int32_t)(v.mxo[EASEL_MX_DST_TIMBRE] * 200.0f));
            for (i = 0; i < va_nd_n; i++)
                h = sig_mix(h, va_nd[i][0] | va_nd[i][1] << 8 | va_nd[i][2] << 16 | va_nd[i][3] << 24);
        } else {
            va_layer_t L[5];
            va_art_layers(&v, L);
            for (i = 0; i < 5u; i++) {
                h = sig_mix(h, (int32_t)(L[i].r * 8.0f));
                h = sig_mix(h, (int32_t)(L[i].a * 400.0f) * 64 + L[i].lobes);
                h = sig_mix(h, (int32_t)(L[i].b * 400.0f));
                h = sig_mix(h, (int32_t)(L[i].rot * 64.0f));
            }
        }
    }
    if (va_all || h != va_sig) {              /* the picture moved: both bands */
        va_band(m, &v, 0);
        va_band(m, &v, VA_BAND);
        va_frames++;
        va_sig = h;
        va_at = now;
        if (m == VA_XY) {                     /* this capture, kept for the next pictures */
            for (i = 0; i < VA_N; i++) {      /* (the one before whole, whatever its length; this one's points) */
                va_hist[0][i][0] = va_hist[1][i][0];
                va_hist[0][i][1] = va_hist[1][i][1];
                if (i < va_pts_n) {
                    va_hist[1][i][0] = (uint8_t)(va_pts[i][0] / 4);
                    va_hist[1][i][1] = (uint8_t)(va_pts[i][1] / 4);
                }
            }
            va_hist_n[0] = va_hist_n[1];
            va_hist_n[1] = (uint16_t)va_pts_n;
        }
    }
    va_all = 0;
    if (ready) {
        SC_FENCE();
        va_state = VA_IDLE;                   /* the buffer is the interrupt's again */
    }
}

static void va_begin(void)                    /* VOLTAGE ART up */
{
    va_on = 1;
    va_all = 1;
    va_mark = ui.acts;
    va_rnd_clock(plat_ms(), 1);               /* (the draws before it: there already, not growing in) */
    va_starts++;
    va_mode_now = set.va;
    va_hist_n[0] = va_hist_n[1] = 0;
    va_xy_fresh = 1;
    va_cyc = 2.5f;                            /* (the windows and the scale from their starts: each time it comes, it
                                              * fits the sound now, in a few captures, whatever it showed before) */
    va_gain = 1.0f;
    va_xy_k = 1.0f;
    if (ann_on()) {                           /* (to a screen reader: what is shown; the page's messages are kept) */
        char t[40];
        text_set(t, "VOLTAGE ART ");
        text_cat(t, VA_LONG[set.va < VA_OFF ? set.va : 0]);
        ann_say(t, 0, ANN_NOW);
    }
}

static void va_end(void)                      /* the hands back: the page as it was, whole */
{
    va_on = 0;
    scr.page = 0xFFu;                         /* (screen(): every region of the page again) */
}

/* VOLTAGE ART may come: VA_IDLE_MS of the hands really off (hands_idle), nothing held (a key, a button), no preset's
 * overlay or edits' warning up (each its own time, on the screen the hands' last), the boot's art done */
static int va_may(uint32_t now)
{
    return hands_idle(now) >= VA_IDLE_MS && !ui.keys && !ui.btn && !po_on && pg_state == PG_IDLE && !ba_on;
}

/* main loop, each frame after the input: VOLTAGE ART comes, or goes */
static void va_frame(uint32_t now)
{
    if (va_on && ui.acts != va_mark)          /* a key, a button, a knob: it has acted on the page already */
        va_end();
    if (va_preview_req) {
        va_preview_req = 0;
        if (set.va != VA_OFF)
            va_begin();
        return;
    }
    if (!va_on && set.va != VA_OFF && va_may(now))
        va_begin();
}

/* BOOT ART (v1.0, task 03): at power-on, BA_MS of the panel's own art before the performance screen: four
 * interwoven curves (harmonographs: two sines at a near-simple ratio, slowly damped, so each spirals in) in the
 * silkscreen's blue, the caps' red, green and yellow, drawn out along their own paths while they turn, then EASEL FM1
 * revealed letter by letter on an aluminium plate, a rule under it. Each start a little different: the curves'
 * phases, ratios' detune, damping and turn from a random state of its own (ba_rs: never the Source of Uncertainty's,
 * nothing the sound uses), seeded by what the RAM held at power-on (a .noinit word: garbage at a cold start, the
 * last seed's successor at a reset), the MASTER pot's reading and the clock. Frames from the main loop, BA_FRAME_MS
 * apart (the two 240 x 120 strips each, as VOLTAGE ART's): nothing blocks, the sound starts as ever. The hands'
 * first act (a key, a button, an encoder, a pressure) ends it at once, and acts as it would anyway (input() came
 * first: its page, its message, its overlay are what the screen shows next). Once a run: not again after a restore */
#define BA_MS 1700u
#define BA_FRAME_MS 50u
#define BA_PTS 160u
#define BA_CURVES 4u
static uint8_t ba_done;                       /* played (or skipped) in this run */
static uint32_t ba_t0, ba_at, ba_mark, ba_frames, ba_seed, ba_rs, ba_px;
static float ba_cp[BA_CURVES][7];             /* each curve: fx, fy, phase x, phase y, damping, turn, turn's speed */
#ifdef PLAT_HOST
static uint8_t host_ba_on;                    /* (the host: off unless "boot_art on": the tests' boots as before) */
static uint32_t host_ba_seed = 1u;
#else
static uint32_t ba_noinit __attribute__((section(".noinit")));
#endif

static uint32_t ba_rand(void)                 /* xorshift32: the art's own */
{
    ba_rs ^= ba_rs << 13;
    ba_rs ^= ba_rs >> 17;
    ba_rs ^= ba_rs << 5;
    return ba_rs;
}
static float ba_u(void) { return (float)(ba_rand() >> 8) * (1.0f / 16777216.0f); }

static void ba_begin(void)                    /* app_ui_init: at a boot, once */
{
    static const float RATIO[BA_CURVES][2] = {{2.0f, 3.0f}, {3.0f, 2.0f}, {1.0f, 2.0f}, {3.0f, 4.0f}};
    uint32_t c;
    if (ba_done)
        return;
    ba_done = 1;
#ifdef PLAT_HOST
    if (!host_ba_on)
        return;
    ba_seed = host_ba_seed;
#else
    ba_seed = ba_noinit ^ (plat_master() << 20) ^ (plat_ms() * 2654435761u) ^ 0x45415345u;
    ba_noinit = ba_seed * 1664525u + 1013904223u;   /* (the next reset's: different again) */
#endif
    ba_rs = ba_seed ? ba_seed : 0x2545F491u;
    for (c = 0; c < 4u; c++)
        ba_rand();
    for (c = 0; c < BA_CURVES; c++) {
        ba_cp[c][0] = RATIO[c][0] + (ba_u() - 0.5f) * 0.04f;
        ba_cp[c][1] = RATIO[c][1] + (ba_u() - 0.5f) * 0.04f;
        ba_cp[c][2] = ba_u() * 6.2831853f;
        ba_cp[c][3] = ba_u() * 6.2831853f;
        ba_cp[c][4] = 0.10f + ba_u() * 0.14f;
        ba_cp[c][5] = ba_u() * 6.2831853f;
        ba_cp[c][6] = (ba_u() < 0.5f ? -1.0f : 1.0f) * (0.00016f + ba_u() * 0.00012f);
    }
    ba_on = 1;
    ba_t0 = ba_at = ba_frames = 0;
    ba_mark = ui.acts;
}

static void ba_end(void)
{
    ba_on = 0;
    scr.page = 0xFFu;                         /* (the page whole at once) */
}

static float ba_ease(float x) { x = x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x; return x * x * (3.0f - 2.0f * x); }

static void ba_band(uint32_t t, int32_t by0)  /* one 240 x 120 strip of the frame at t ms */
{
    static const uint16_t INK[BA_CURVES] = {C_BLUE, C_RED, C_GREEN, C_YEL};
    const char *name = "LESAE", *tag = "FM1";   /* (task 09: LESAEFM1, one word: no gap between the two) */
    float grow = ba_ease((float)t / 1150.0f);
    int32_t c, i, n, we = text_w(&ES_B21, name), wt = text_w(&ES_B21, tag), x0 = 120 - (we + wt) / 2;
    int32_t ty = 112, th = cap_h(&ES_B21);
    cv_begin(240, 120, C_ALU);
    cv_oy = -by0;
    va_by0 = by0;
    va_by1 = by0 + 120;
    va_xw = 240;
    n = (int32_t)(grow * (float)BA_PTS);
    for (c = 0; c < (int32_t)BA_CURVES && n > 1; c++) {   /* the curves, drawn out as far as grow, turning */
        const float *p = ba_cp[c];
        float rot = p[5] + p[6] * (float)t, cr = fm_cosf(rot), sr = fm_sinf(rot);
        float ax = 86.0f - 7.0f * (float)c, ay = 76.0f - 6.0f * (float)c;
        for (i = 0; i < n; i++) {
            float s = 6.2831853f * 1.15f * (float)i / (float)(BA_PTS - 1u), d = 1.0f - p[4] * s * (1.0f / 6.2831853f);
            float x = ax * fm_sinf(p[0] * s + p[2]) * d, y = ay * fm_sinf(p[1] * s + p[3]) * d;
            va_pts[i][0] = (int16_t)((120.0f + x * cr - y * sr) * 4.0f);
            va_pts[i][1] = (int16_t)((116.0f + x * sr + y * cr) * 4.0f);
        }
        va_poly((uint32_t)n, 0, c == 3 ? 2.0f : 1.7f, INK[c], 236);
    }
    if (t >= 480u) {                          /* the plate: the curves under the name fade back (its edges feathered) */
        int32_t a = (int32_t)(225.0f * ba_ease((float)(t - 480u) / 220.0f)), x, y;
        int32_t l = x0 - 18, r = x0 + we + wt + 18, top = ty - 14, bot = ty + th + 16;
        for (y = top; y < bot; y++)
            for (x = l; x < r; x++) {
                int32_t e = x - l < r - 1 - x ? x - l : r - 1 - x, f = y - top < bot - 1 - y ? y - top : bot - 1 - y;
                e = e < f ? e : f;
                cv_mix(x, y, C_ALU, e >= 9 ? a : a * (e + 1) / 10);
            }
    }
    if (t >= 560u) {                          /* the name, a letter every 70 ms: LESAE, then FM1 */
        char a[6], b[4];
        int32_t k = (int32_t)((t - 560u) / 70u) + 1, ne = k < 5 ? k : 5, nf = k > 6 ? (k - 6 < 3 ? k - 6 : 3) : 0;
        for (i = 0; i < ne; i++)
            a[i] = name[i];
        a[ne] = 0;
        for (i = 0; i < nf; i++)
            b[i] = tag[i];
        b[nf] = 0;
        text_at(x0, ty, &ES_B21, a, C_BLUE, 0);
        text_at(x0 + we, ty, &ES_B21, b, C_RED, 0);
    }
    if (t >= 1150u) {                         /* the rule under it, drawn out; a green and a yellow point at its end */
        int32_t len = (int32_t)((float)(we + wt) * ba_ease((float)(t - 1150u) / 320.0f));
        cv_rect(x0, ty + th + 6, len, 2, C_BLUE);
        if (len > 6) {
            va_dot((float)(x0 + len + 5), (float)(ty + th + 7), 1.8f, C_GREEN);
            va_dot((float)(x0 + len + 11), (float)(ty + th + 7), 1.8f, C_YEL);
        }
    }
    va_xw = VA_PW;
    cv_oy = 0;
    ui_blit(0, (uint32_t)by0);
    ba_px += 240u * 120u;
}

static int ba_screen(uint32_t now)            /* screen(), BOOT ART up: 1 drawn (or waiting its frame), 0 over */
{
    uint32_t t;
    if (ui.acts != ba_mark || ui.keys || ui.btn) {   /* the hands: at once, theirs */
        ba_end();
        return 0;
    }
    if (!ba_frames)
        ba_t0 = now;
    t = now - ba_t0;
    if (t >= BA_MS) {
        ba_end();
        return 0;
    }
    if (ba_frames && now - ba_at < BA_FRAME_MS)
        return 1;
    ba_at = now;
    ba_frames++;
    ba_band(t, 0);
    ba_band(t, 120);
    return 1;
}

/* SETUP: the four visualisers (the one picked filled), when VOLTAGE ART comes, the hands' idle time now */
static void st_box(uint32_t now, int all)
{
    uint32_t h = 2166136261u, idle = hands_idle(now) / 1000u;
    int32_t i;
    char t[32], n[12];
    h = sig_mix(h, set.va);
    h = sig_mix(h, (int32_t)(idle > 99u ? 99u : idle));
    if (!all && (h == scr.box || now - scr.box_at < SCOPE_MS))
        return;
    scr.box = h;
    scr.box_at = now;
    cv_begin(SC_W, SC_H, C_ALU);
    text_at(6, 4, &ES_B10, "VOLTAGE ART", C_BLUE, 0);
    for (i = 0; i < 4; i++) {                 /* the visualisers, 2 x 2 */
        int32_t x = 6 + (i % 2) * 70, y = 17 + (i / 2) * 19, on = i == (int32_t)set.va;
        cv_rect(x, y, 66, 16, on ? C_BLUE : O_GRID);
        if (!on)
            cv_rect(x + 1, y + 1, 64, 14, C_ALU);
        text_at(x + 33, y + 4, &ES_B10, VA_SHORT[i], on ? O_LIGHT : C_BLUE, 1);
    }
    cv_rect(150, 4, 1, SC_H - 8, O_GRID);
    text_at(186, 6, &ES_B10, set.va == VA_OFF ? "OFF" : "AFTER", set.va == VA_OFF ? C_RED : C_BLUE, 1);
    if (set.va != VA_OFF)
        text_at(186, 19, &ES_B10, "30 S IDLE", C_BLK, 1);
    int_text((int32_t)(idle > 99u ? 99u : idle), n);
    text_set(t, "IDLE ");
    text_cat(t, n);
    text_cat(t, " S");
    text_at(186, 37, &ES_R10, t, O_TICK, 1);
    box_frame();
    ui_blit(SC_X, SC_Y);
    scr.n_box++;
}

/* KEYBOARD (GLO, its second page) and ARP / CLOCK (ARP): the former provisional pages, as the panel's. Three cells
 * each, from the engine's own state as the main loop reads it (single words: a new value at the next frame at worst):
 *   KEYBOARD   PRESSURE (the smoothed pressure the matrix gets, UNI / BI), GLIDE (the portamento's mode and time, the
 *              distance the pitch has left to glide), NOTE (the note sounding, the notes held)
 *   ARP/CLOCK  ARP (its mode, its note, the notes held), CLOCK (MIDI clock: a lamp while running, the tempo, INT / MIDI),
 *              PULSE (the pulser's firings, which the clock drives in MIDI sync: a lamp; the division) */
static void cell3(const char *const *title)  /* three cells' titles and rules, on a new canvas */
{
    int32_t i;
    cv_begin(SC_W, SC_H, C_ALU);
    for (i = 0; i < 3; i++) {
        if (i)
            cv_rect(73 * i, 4, 1, SC_H - 8, O_GRID);
        text_at(73 * i + 36, 4, &ES_B10, title[i], C_BLUE, 1);
    }
}

static void kb_box(uint32_t now, int all)
{
    static const char *const T[3] = {"PRESSURE", "GLIDE", "NOTE"};
    uint32_t h = 2166136261u;
    int32_t pf = (int32_t)(fm_clampf(press_sm, 0.0f, 1.0f) * 26.0f + 0.5f), note = voice_note, held = notes.n;
    float dist = glide.cur - glide.tgt;
    int32_t gw = (int32_t)(fm_clampf(dist < 0.0f ? -dist : dist, 0.0f, 12.0f) * 50.0f / 12.0f + 0.5f);
    char t[16];
    h = sig_mix(h, pf);
    h = sig_mix(h, press_bi * 16 + porta_i * 4 + seq_cont);
    h = sig_mix(h, glide_i * 64 + gw);
    h = sig_mix(h, note * 64 + held);
    if (!all && (h == scr.box || now - scr.box_at < SCOPE_MS))
        return;
    scr.box = h;
    scr.box_at = now;
    cell3(T);
    cv_rect(31, 16, 12, 28, C_BLUE);          /* the pressure */
    cv_rect(32, 17, 10, 26, C_ALU);
    cv_rect(32, 43 - pf, 10, pf, C_RED);
    text_at(36, 47, &ES_R10, press_bi ? "BI" : "UNI", C_BLK, 1);
    text_at(109, 17, &ES_B10, PORTA_NAME[clamp(porta_i, 0, PORTA_MODES - 1)], C_BLK, 1);   /* the glide */
    t[0] = 0;
    time_text(GLIDE_MS[clamp(glide_i, 0, GLIDE_N - 1)], t);
    text_at(109, 30, &ES_R10, t, C_BLUE, 1);
    cv_rect(84, 44, 52, 6, C_BLUE);
    cv_rect(85, 45, 50, 4, C_ALU);
    cv_rect(85, 45, gw, 4, C_BLUE);
    if (note >= 0)                            /* the note */
        note_name(note, t);
    else
        text_set(t, "--");
    text_at(182, 17, &ES_B14, t, note >= 0 ? C_BLK : O_TICK, 1);
    int_text(held, t);
    text_at(182, 35, &ES_R10, held == 1 ? "1 HELD" : held ? "HELD" : "NONE HELD", C_BLUE, 1);
    if (held > 1)
        text_at(158, 35, &ES_R10, t, C_BLUE, 1);
    text_at(182, 47, &ES_R10, seq_cont ? "SEQ CONT" : "SEQ QUANT", O_TICK, 1);
    box_frame();
    ui_blit(SC_X, SC_Y);
    scr.n_box++;
}

static void ck_box(uint32_t now, int all)
{
    static const char *const T[3] = {"ARP", "CLOCK", "PULSE"};
    uint32_t h = 2166136261u;
    vis_t v;
    int32_t an = arp_note, midi = arp_sync == ES_CLOCK && sync_i == SYNC_MIDI, run, bpm, lamp;
    /* the clock the arpeggiator plays on: MIDI's (running or not, its measured tempo), the internal master's (always
     * running, CLOCK's TEMPO), or its own (FREE: running while it steps, its TEMPO) */
    run = midi ? clk.running && !clk_lost : arp_sync == ES_CLOCK ? 1 : an >= 0;
    bpm = midi ? midi_bpm() : arp_sync == ES_CLOCK ? (int32_t)mc_bpm() : arp_bpm;
    char t[16];
    vis_take(&v);
    lamp = (v.valid & VIS_HOME) && v.p_age < LAMP_BLOCKS;
    h = sig_mix(h, arp_i * 256 + an);
    h = sig_mix(h, notes.n);
    h = sig_mix(h, run * 1000 + bpm);
    h = sig_mix(h, sync_i * 64 + div_i * 2 + lamp);
    h = sig_mix(h, arp_bpm);
    h = sig_mix(h, pulse_mode_i);
    h = sig_mix(h, arp_sync * 4 + pul_sync * 2 + clk_lost);
    h = sig_mix(h, pul_div * 1000 + pulse_per_i);
    if (!all && (h == scr.box || now - scr.box_at < SCOPE_MS))
        return;
    scr.box = h;
    scr.box_at = now;
    cell3(T);
    text_at(36, 17, &ES_B10, ARP_NAME[clamp(arp_i, 0, EASEL_ARP_MODES - 1)], C_BLK, 1);   /* the arpeggiator */
    if (an >= 0)
        note_name(an, t);
    else
        text_set(t, "--");
    text_at(36, 31, &ES_B12, t, an >= 0 ? C_BLK : O_TICK, 1);
    int_text(notes.n, t);
    text_cat(t, " HELD");
    text_at(36, 47, &ES_R10, t, C_BLUE, 1);
    cv_disk(88, 22, 64, C_BLK);               /* the clock */
    cv_disk(88, 22, 36, run ? C_GREEN : C_ALU);
    text_at(98, 18, &ES_B10, run ? "RUN" : "STOP", run ? C_BLK : O_TICK, 0);
    if (bpm > 0)
        int_text(bpm, t);
    else
        text_set(t, "--");
    text_cat(t, " BPM");
    text_at(109, 33, &ES_R10, t, C_BLUE, 1);
    text_at(109, 47, &ES_R10, arp_sync != ES_CLOCK ? "FREE" : midi && clk_lost ? "MIDI LOST" :
                              SYNC_NAME[clamp(sync_i, 0, SYNC_COUNT - 1)], midi && clk_lost ? C_RED : O_TICK, 1);
    cv_disk(161, 22, 64, C_BLK);              /* the pulser */
    cv_disk(161, 22, 36, lamp ? C_RED : C_ALU);
    text_at(171, 18, &ES_B10, PULSE_NAME[clamp(pulse_mode_i, 0, EASEL_PULSER_COUNT - 1)], C_BLK, 0);
    pulse_knob_text(1u, t);                   /* its period, or its division on the clock */
    text_at(182, 33, &ES_R10, t, C_BLUE, 1);
    text_at(182, 47, &ES_R10, pul_sync == ES_CLOCK ? "CLOCK" : "FREE", O_TICK, 1);
    box_frame();
    ui_blit(SC_X, SC_Y);
    scr.n_box++;
}

/* CLOCK (ARP, its second page; task 07): the master clock as the player needs to read it at a glance. Left: the beat (a
 * lamp lit at each quarter while it runs), the tempo (INT: CLOCK's TEMPO; MIDI: measured, "--" before one), the source
 * and its state (INT RUN; MIDI RUN, STOP, LOST in red, NO CLOCK before a tick). Right: the three engines, each FREE (its
 * own tempo or period, grey) or CLOCK (its division on the clock, black) */
static uint32_t mc_beats_seen, mc_beat_at;
static void mc_box(uint32_t now, int all)
{
    static const char *const NM[3] = {"ARP", "PATTERN", "PULSER"};
    uint32_t h = 2166136261u;
    int32_t midi = sync_i == SYNC_MIDI, run, bpm, lamp, i;
    const char *state;
    char t[24], v[16];
    if (mc_beats != mc_beats_seen) {
        mc_beats_seen = mc_beats;
        mc_beat_at = now;
    }
    run = midi ? clk.running && !clk_lost : 1;
    bpm = midi ? midi_bpm() : (int32_t)mc_bpm();
    lamp = run && now - mc_beat_at < 120u;
    state = !midi ? "INT  RUN" : !clk.seen ? "MIDI  NO CLOCK" : clk_lost ? "MIDI  LOST" : clk.running ? "MIDI  RUN"
          : "MIDI  STOP";
    h = sig_mix(h, bpm * 4 + lamp * 2 + run);
    h = sig_mix(h, midi * 16 + clk.seen * 8 + clk_lost * 4 + clk.running);
    h = sig_mix(h, arp_sync * 4 + ptn_sync * 2 + pul_sync);
    h = sig_mix(h, div_i * 64 + ptn_div_i * 8 + pul_div);
    h = sig_mix(h, arp_bpm * 256 + ptn_bpm);
    h = sig_mix(h, pulse_per_i * 4 + pulse_mode_i);
    if (!all && (h == scr.box || now - scr.box_at < SCOPE_MS))
        return;
    scr.box = h;
    scr.box_at = now;
    cv_begin(SC_W, SC_H, C_ALU);
    cv_disk(14, 12, 64, C_BLK);               /* the beat */
    cv_disk(14, 12, 36, lamp ? C_RED : C_ALU);
    if (bpm > 0)
        int_text(bpm, t);
    else
        text_set(t, "--");
    text_at(54, 4, &ES_B21, t, run ? C_BLK : O_TICK, 1);
    text_at(54, 30, &ES_R10, "BPM", C_BLUE, 1);
    text_at(48, 44, &ES_B10, state, midi && clk_lost ? C_RED : C_BLK, 1);
    cv_rect(97, 4, 1, SC_H - 8, O_GRID);
    for (i = 0; i < 3; i++) {
        int32_t s = i == 0 ? arp_sync : i == 1 ? ptn_sync : pul_sync, y = 6 + 18 * i;
        text_at(103, y, &ES_B10, NM[i], C_BLUE, 0);
        if (s == ES_CLOCK) {
            if (i == 2)
                pulse_knob_text(1u, v);
            else
                text_set(v, CLK_DIV_NAME[clamp(i == 0 ? div_i : ptn_div_i, 0, CLK_DIV_N - 1)]);
            text_set(t, "CLOCK ");
            text_cat(t, v);
        } else {
            if (i == 2) {
                v[0] = 0;
                time_text(period_ms(), v);
            } else
                tempo_text(ES_FREE, i == 0 ? arp_bpm : ptn_bpm, v);
            text_set(t, "FREE ");
            text_cat(t, v);
            if (i < 2 && text_w(&ES_R10, t) > SC_W - 4 - 103 - text_w(&ES_B10, NM[i]) - 6) {
                text_set(t, "FREE ");         /* (too long beside its name: the tempo without its unit) */
                int_text(i == 0 ? arp_bpm : ptn_bpm, v);
                text_cat(t, v);
            }
        }
        if (text_w(&ES_R10, t) > SC_W - 4 - 103 - text_w(&ES_B10, NM[i]) - 6)
            text_set(t, v);                   /* (still too long: the value alone) */
        text_at(SC_W - 4, y + 1, &ES_R10, t, s == ES_CLOCK ? C_BLK : O_TICK, 2);
    }
    box_frame();
    ui_blit(SC_X, SC_Y);
    scr.n_box++;
}

/* PATTERN SEQUENCER: the display in three strips, each drawn only when what it shows changes (the screen's partial
 * updates): at the top the transport, a lamp (PLAY green, REC red, STOP an empty ring) and its word, the notes held;
 * in the middle the notes as bars on a time line, their pitch upwards (the pattern's range, an octave at least), a
 * stem under each for its velocity, a dash on each step no note touches (a silence), the beats and bars ruled, a note
 * past LENGTH greyed; at the bottom the steps, the one playing (or recorded, or the STEP cursor) lit: it alone moves as
 * the pattern plays, a strip 220 x 9. During a take its notes are shown as they come. */
#define PB_X0 5                               /* the time line's columns in the display */
#define PB_X1 214
#define PB_TOP 12                             /* the strips' rows in the display: 0..11, 12..49, 50..58 */
#define PB_LANE 50
static uint32_t pb_sig_a, pb_sig_b, pb_at;
static int32_t pb_head = -2, pb_view_c;
static uint8_t pb_ink_c;

static const easel_pattern_t *pb_src(void)    /* what is shown: the take while there is one */
{
    return ptn_stepping || ptn_state == PS_REC || ptn_state == PS_ARM ? &ptn_take : &pat;
}

static int32_t pb_view(const easel_pattern_t *p)   /* the steps across the display */
{
    int32_t v, i;
    if (ptn_stepping)
        v = (int32_t)ptn_cur + 1;
    else if (ptn_state == PS_ARM || ptn_state == PS_REC)
        v = (int32_t)(ptn_pos / EASEL_PAT_POS_STEP) + 1;
    else {                                    /* the loop, and any note kept past it (LENGTH shortened) */
        v = p->steps;
        for (i = 0; i < p->n; i++) {
            int32_t e = ((int32_t)p->ev[i].t + (int32_t)p->ev[i].len + (int32_t)EASEL_PAT_SUB - 1) / (int32_t)EASEL_PAT_SUB;
            v = e > v ? e : v;
        }
        return clamp(v, 1, (int32_t)EASEL_PAT_STEPS);
    }
    return clamp((v + 15) / 16 * 16, 16, (int32_t)EASEL_PAT_STEPS);   /* a take: in 16s, growing */
}

static int32_t pb_x(int32_t sub, int32_t view)   /* a time (sub-ticks) -> a column */
{
    return PB_X0 + sub * (PB_X1 - PB_X0) / (view * (int32_t)EASEL_PAT_SUB);   /* (< 32768 x 209: 32 bits) */
}

static int32_t pb_spb(void) { return 24 / (int32_t)ptn_div24(); }   /* steps a beat (1/4: 1 .. 1/32: 8) */

static void pb_status(const easel_pattern_t *p)
{
    char t[24], n[12];
    uint8_t st = ptn_state;
    int wait = st == PS_PLAY && ptn_midi() && (!clk.running || ptn_mlost);
    uint16_t lamp = st == PS_PLAY ? C_GREEN : ptn_taking() ? C_RED : C_ALU;
    cv_begin(SC_W, PB_TOP, C_ALU);
    cv_rect(0, 0, SC_W, 1, C_BLUE);
    cv_rect(0, 0, 1, PB_TOP, C_BLUE);
    cv_rect(SC_W - 1, 0, 1, PB_TOP, C_BLUE);
    cv_disk(9, 6, 36, C_BLK);
    cv_disk(9, 6, 20, lamp);
    if (ptn_stepping) {
        text_set(t, "STEP REC ");
        int_text((int32_t)ptn_cur + 1, n);
        text_cat(t, n);
    } else
        text_set(t, st == PS_PLAY ? (wait ? "PLAY: WAIT MIDI" : "PLAY") : st == PS_ARM ? "REC: PLAY A NOTE"
                    : st == PS_REC ? "REC" : ptn_clr == PC_ASK ? "CLEAR? REC AGAIN" : "STOP");
    if (pn_g != PG_IDLE && !ptn_taking())     /* (task 08) ALGO's warning: the pattern in use not saved */
        text_set(t, pn_g == PG_READY ? "ALGO: DISCARD, LOAD" : "NOT SAVED: LET GO");
    text_at(17, 3, &ES_B10, t, ptn_taking() || ptn_clr == PC_ASK || pn_g != PG_IDLE ? C_RED : C_BLK, 0);
    {
        int32_t lw = 17 + text_w(&ES_B10, t) + 8;
        char s2[40], lb[16];
        int_text(p->n, s2);
        text_cat(s2, p->n == 1 ? " NOTE" : " NOTES");
        if (!p->n)
            text_set(s2, "NO NOTES");
        lb[0] = 0;
        if (!ptn_taking())                    /* its slot (P05, P05*, NEW, NEXT P07) before the count, if they fit */
            pn_label(lb);
        if (lb[0]) {
            char both[56];
            text_set(both, lb);
            text_cat(both, "  ");
            text_cat(both, s2);
            if (lw + text_w(&ES_R10, both) <= SC_W - 6)
                text_set(s2, both);
            else if (lw + text_w(&ES_R10, lb) <= SC_W - 6)
                text_set(s2, lb);
        }
        text_at(SC_W - 6, 3, &ES_R10, s2, C_BLUE, 2);
    }
    ui_blit(SC_X, SC_Y);
}

static void pb_notes(const easel_pattern_t *p, int32_t view)
{
    int32_t i, s, lo = 127, hi = 0, span, spb = pb_spb(), loop_sub = (int32_t)p->steps * (int32_t)EASEL_PAT_SUB;
    int32_t bw = pb_x((int32_t)EASEL_PAT_SUB * spb, view) - PB_X0, sw = pb_x((int32_t)EASEL_PAT_SUB, view) - PB_X0;
    cv_begin(SC_W, PB_LANE - PB_TOP, C_ALU);   /* rows 12..49 of the display: y below is from row 12 */
    cv_rect(0, 0, 1, PB_LANE - PB_TOP, C_BLUE);
    cv_rect(SC_W - 1, 0, 1, PB_LANE - PB_TOP, C_BLUE);
    for (s = 1; s < view; s++)               /* the beats (if they are 4 pixels apart), the bars (4 beats) */
        if (s % spb == 0 && (bw >= 4 || s % (4 * spb) == 0))
            cv_rect(pb_x(s * (int32_t)EASEL_PAT_SUB, view), 1, 1, 29, s % (4 * spb) ? O_GRID : O_TICK);
    for (i = 0; i < p->n; i++) {
        lo = p->ev[i].note < lo ? p->ev[i].note : lo;
        hi = p->ev[i].note > hi ? p->ev[i].note : hi;
    }
    span = hi - lo;
    if (span < 12) {                          /* an octave at least, centred */
        lo -= (12 - span) / 2;
        span = 12;
    }
    if (sw >= 3)                              /* the silences: a dash on each step no note touches */
        for (s = 0; s < view; s++) {
            int32_t a = s * (int32_t)EASEL_PAT_SUB, b = a + (int32_t)EASEL_PAT_SUB, hit = 0;
            for (i = 0; i < p->n && !hit; i++)
                hit = (int32_t)p->ev[i].t < b && (int32_t)p->ev[i].t + (int32_t)p->ev[i].len > a;
            if (!hit)                         /* (half the step, centred: a dash, not a line) */
                cv_rect(pb_x(a, view) + sw / 4, 15, sw / 2 > 1 ? sw / 2 : 1, 1, O_TICK);
        }
    for (i = 0; i < p->n; i++) {              /* the notes: a bar each at its pitch; its velocity's stem (a LIVE take's
                                               * note still held: to now) */
        int32_t len = (int32_t)p->ev[i].len, a, b;
        if (ptn_state == PS_REC && i == ptn_rec.open) {
            int32_t now_sub = (int32_t)(ptn_pos / EASEL_PAT_POS_SUB) - (int32_t)p->ev[i].t;
            len = now_sub > len ? now_sub : len;
        }
        a = pb_x(p->ev[i].t, view);
        b = pb_x((int32_t)p->ev[i].t + len, view);
        int32_t y = 28 - ((int32_t)p->ev[i].note - lo) * 25 / span, h = 1 + (int32_t)p->ev[i].vel * 5 / 127;
        uint16_t ink = (int32_t)p->ev[i].t < loop_sub || ptn_taking() ? C_BLK : O_GRID;
        cv_rect(a, y - 1, b - a > 2 ? b - a : 2, 3, ink);
        cv_rect(a, 37 - h, 1, h, (int32_t)p->ev[i].t < loop_sub || ptn_taking() ? C_BLUE : O_GRID);
    }
    if (!ptn_taking() && view > p->steps)     /* the loop's end, notes kept past it */
        cv_rect(pb_x(loop_sub, view), 1, 1, 36, C_BLUE);
    ui_blit(SC_X, SC_Y + PB_TOP);
}

static void pb_lane(int32_t view, int32_t head, uint16_t ink)   /* the steps, the one at head lit */
{
    int32_t s, spb = pb_spb();
    cv_begin(SC_W, SC_H - PB_LANE, C_ALU);   /* rows 50..58 */
    cv_rect(0, 0, 1, SC_H - PB_LANE, C_BLUE);
    cv_rect(SC_W - 1, 0, 1, SC_H - PB_LANE, C_BLUE);
    cv_rect(0, SC_H - PB_LANE - 1, SC_W, 1, C_BLUE);
    for (s = 0; s < view; s++) {
        int32_t a = pb_x(s * (int32_t)EASEL_PAT_SUB, view), b = pb_x((s + 1) * (int32_t)EASEL_PAT_SUB, view);
        if (s == head)
            cv_rect(a, 1, b - a > 1 ? b - a - (b - a > 3) : 1, 6, ink);
        else
            cv_rect(a, s % spb ? 5 : 3, 1, s % spb ? 2 : 4, s % (4 * spb) ? O_TICK : C_BLUE);
    }
    ui_blit(SC_X, SC_Y + PB_LANE);
}

static void ptn_box(uint32_t now, int all)
{
    const easel_pattern_t *p = pb_src();
    int32_t view = pb_view(p), head = -1, i;
    uint32_t a = 2166136261u, b = 2166136261u;
    uint8_t st = ptn_state, ink;
    a = sig_mix(a, st * 64 + ptn_stepping * 8 + ptn_clr * 2 +
                   (st == PS_PLAY && ptn_midi() && (!clk.running || ptn_mlost)));
    a = sig_mix(a, (int32_t)ptn_cur * 128 + p->n);
    a = sig_mix(a, pn_next * 4096 + pn_cur * 16 + pn_g * 4 + (ptn_taking() ? 0 : pn_edited() + 2 * (pat.n > 0)));
    if (all || a != pb_sig_a) {               /* the transport */
        pb_sig_a = a;
        pb_status(p);
    }
    b = sig_mix(b, view * 256 + p->steps);    /* the notes: what changed them (a take: its count, its last note) */
    b = sig_mix(b, (int32_t)ptn_rev() * 2 + ptn_taking());
    b = sig_mix(b, p->n * 8 + ptn_div_i);
    b = sig_mix(b, ptn_state == PS_REC && ptn_rec.open >= 0 ? (int32_t)(ptn_pos / (EASEL_PAT_POS_STEP / 4u)) : -1);
    if (p->n)
        b = sig_mix(b, (int32_t)p->ev[p->n - 1].t * 64 + p->ev[p->n - 1].len + p->ev[p->n - 1].note * 4096);
    for (i = 0; i < p->n && !ptn_taking(); i += 7)   /* (a sample of the rest: a pattern changes whole) */
        b = sig_mix(b, p->ev[i].note + p->ev[i].t);
    if (all || (b != pb_sig_b && now - pb_at >= SCOPE_MS)) {
        pb_sig_b = b;
        pb_at = now;
        pb_notes(p, view);
    }
    if (ptn_stepping)                         /* the step lit: the cursor, the take's time, the player's */
        head = (int32_t)ptn_cur;
    else if (st == PS_REC || (st == PS_PLAY && !ptn_cued && !(ptn_midi() && (!clk.running || ptn_mlost))))
        head = (int32_t)(ptn_pos / EASEL_PAT_POS_STEP);
    ink = st == PS_PLAY ? 1u : 2u;
    if (all || head != pb_head || view != pb_view_c || ink != pb_ink_c) {
        pb_head = head;
        pb_view_c = view;
        pb_ink_c = ink;
        pb_lane(view, head, ink == 1u ? C_GREEN : C_RED);
        scr.n_box++;
    }
}

static void scr_again(void) { scr.page = 0xFFu; }

/* the overlays (PRESET's, the edits' warning): the panel's parts over the whole screen. The header (EASEL, what this
 * is), a band (blue: a preset; red: the warning), the display framed with the name in the big face (ES_B21) and what
 * it is, what the hands can do, a bar of the time left; drawn whole when what they show changes, the bar alone as it
 * runs down. ov_sig: what was drawn */
static uint32_t ov_sig, ov_bar;
static void ov_line(int32_t y, const felucca_font_t *f, const char *t, uint16_t c)   /* centred, its capitals at y */
{
    text_at(120, y, f, t, c, 1);
}

static void ov_draw(int warn, uint32_t left_ms, uint32_t total_ms, uint32_t now)
{
    char t[64], n[12];                        /* (t: "N OF M  -  PATTERN P01 KEPT: NOT SAVED" at most, task 08) */
    int32_t pos = pr_list_pos() + 1, cnt, k, nm, bar;
    const felucca_font_t *big;
    uint32_t h = 2166136261u, i;
    cnt = pr_list(-1, &k, &nm);
    h = sig_mix(h, warn * 4 + (warn ? pg_state : 0) + (warn ? pg_from * 16 : 0));
    h = sig_mix(h, pr_kind * 1000 + pr_num);
    h = sig_mix(h, pos * 1000 + cnt);
    h = sig_mix(h, pr_link * 8 + po_link_st);
    for (i = 0; pr_name[i]; i++)
        h = sig_mix(h, pr_name[i]);
    bar = (int32_t)(left_ms > total_ms ? 218u : left_ms * 218u / total_ms);
    if (h != ov_sig || scr.page != 0xFEu) {   /* (0xFE: an overlay drawn; a page's change brings it back whole) */
        ov_sig = h;
        ov_bar = 0xFFFFu;
        scr.page = 0xFEu;
        cv_begin(240, 59, C_ALU);             /* rows 0..58: EASEL, what this is; the band */
        brand_at(10, 7, &ES_B21);
        text_at(230, 12, &ES_B14, warn ? "EDITED" : "PRESET", warn ? C_RED : C_BLUE, 2);
        cv_rect(10, 32, 220, 20, warn ? C_RED : C_BLUE);
        if (warn)
            text_set(t, "UNSAVED EDITS");
        else {
            text_set(t, pr_kind == PK_INIT ? "INIT" : PK_NAME[pr_kind]);
            if (pr_kind != PK_INIT) {
                int_text(pr_num + 1, n);
                text_cat(t, " ");
                text_cat(t, n);
            }
        }
        text_at(120, 32 + (20 - cap_h(&ES_B14)) / 2, &ES_B14, t, O_LIGHT, 1);
        ui_blit(0, 0);
        cv_begin(240, 120, C_ALU);            /* rows 59..178: the display, the name big */
        cv_rect(10, 0, 220, 1, C_BLUE);
        cv_rect(10, 59, 220, 1, C_BLUE);
        cv_rect(10, 0, 1, 60, C_BLUE);
        cv_rect(229, 0, 1, 60, C_BLUE);
        if (warn) {
            ov_line(9, &ES_B10, "THE SOUND NOW, NOT SAVED:", C_RED);
        } else {
            pr_cat_name(pr_kind, pr_num, t);  /* its category (ALGO's jumps: the band has its bank and number) */
            ov_line(9, &ES_B10, t, C_BLUE);
        }
        big = text_w(&ES_B21, pr_name) <= 210 ? &ES_B21 : &ES_B14;
        ov_line(big == &ES_B21 ? 27 : 30, big, pr_name, C_BLK);
        int_text(pos, t);
        text_cat(t, " OF ");
        int_text(cnt, n);
        text_cat(t, n);
        if (pr_link > 0 && !warn) {           /* (task 08) its pattern, and what PATTERN RECALL did with it */
            char l[40];
            static const char *const W[5] = {"", " IN", " AT THE LOOP'S END", " KEPT: NOT SAVED", " EMPTY"};
            text_set(l, "PATTERN ");
            pn_slot_name(pr_link - 1, n);
            text_cat(l, n);
            text_cat(l, W[po_link_st < 5 ? po_link_st : 0]);
            text_cat(t, "  -  ");
            text_cat(t, l);
            if (text_w(&ES_R10, t) > 206)
                text_set(t, l);
        }
        ov_line(48, &ES_R10, t, pr_link > 0 && !warn ? C_BLUE : O_TICK);   /* (its pattern: in the panel's blue) */
        if (warn) {                           /* what the hands can do now: once both are still, each one's */
            int rdy = pg_state == PG_READY;   /* (ARMED: the choices shown, dim, under what to do first) */
            if (rdy)
                ov_line(66, &ES_B12, pg_from == EN_PRESET ? "PRESET AGAIN: DISCARD, LOAD" : "ALGO AGAIN: DISCARD, JUMP",
                        C_RED);
            else
                ov_line(66, &ES_B12, "LET GO OF THE KNOB...", C_BLK);
            ov_line(82, &ES_B12, pg_from == EN_PRESET ? "ALGO: DISCARD, REVERT" : "PRESET: DISCARD, LOAD",
                    rdy ? C_RED : O_TICK);
            ov_line(98, &ES_R10, "SAVE KEEPS THE EDITS", C_BLUE);
            ov_line(110, &ES_R10, "ANY OTHER CONTROL: CANCEL", C_BLUE);
        } else {
            ov_line(66, &ES_B12, "TURN PRESET: NEXT, PREVIOUS", C_BLUE);
            ov_line(82, &ES_B12, "TURN ALGO: CATEGORY", C_BLUE);
            ov_line(102, &ES_R10, "ANY OTHER CONTROL: BACK TO THE PAGE", C_BLUE);
        }
        ui_blit(0, 59);
        cv_begin(240, 61, C_ALU);             /* rows 179..239: the time left; the footer */
        cv_rect(10, 50, 220, 1, C_BLUE);
        text_at(10, 60 - cap_h(&ES_B10), &ES_B10, warn ? "PRESET: EDITED" : "PRESET", C_BLUE, 0);
        text_at(230, 60 - cap_h(&ES_B10), &ES_B10, warn ? "3 S" : "1.5 S", C_BLUE, 2);
        ui_blit(0, 179);
        scr.n_full++;
    }
    if ((uint32_t)bar != ov_bar) {            /* the bar: the time left */
        ov_bar = (uint32_t)bar;
        cv_begin(220, 6, C_ALU);
        cv_rect(0, 0, 220, 6, warn ? C_RED : C_BLUE);
        cv_rect(1, 1, 218, 4, C_ALU);
        cv_rect(1, 1, bar, 4, warn ? C_RED : C_BLUE);
        ui_blit(10, 190);
    }
    (void)now;
}

static void screen(uint32_t now)
{
    int all;
    uint32_t m;
    char t[80];
    if (ba_on && ba_screen(now)) {            /* BOOT ART: its frames (the hands' first act ends it: the page) */
        vis_on = 0;
        return;
    }
    if (va_on) {                              /* VOLTAGE ART: what the visualisers need from the engine, its screen */
        vis_on = VIS_HOME | VIS_RND | VIS_SEQ | VIS_LPG | VIS_ENV | VIS_MX;
        va_screen(now);
        return;
    }
    if (pg_state != PG_IDLE || po_on) {       /* an overlay over the page: the warning first, then PRESET's */
        vis_on = 0;
        if (pg_state != PG_IDLE)
            ov_draw(1, PG_WAIT_MS - (now - pg_last < PG_WAIT_MS ? now - pg_last : PG_WAIT_MS), PG_WAIT_MS, now);
        else
            ov_draw(0, (int32_t)(po_until - now) > 0 ? po_until - now : 0, PO_MS, now);
        return;
    }
    all = scr.page != page;
    m = module_of(page);
    vis_on = m == M_ENV ? VIS_ENV : page == PAGE_MIX ? VIS_LPG : m == M_PULSE ? (page == PAGE_PULSE ? VIS_PULSE : VIS_RND)
           : m == M_SEQ ? VIS_SEQ : m == M_RVB ? VIS_RVB : m == M_PATCH ? VIS_MX : m == M_PERF ? VIS_HOME
           : page == PAGE_HOME ? VIS_HOME | VIS_RND | VIS_SEQ | VIS_LPG : page == PAGE_EXPER ? VIS_RND : 0u;
                                              /* (the engine's snapshot: only what is shown) */
    if (all) {                                /* a new page: every region (every page the panel's now) */
        scr.page = page;
        scr.n_full++;
        if (m == M_HOME)
            hm_static();
        else if (page == PAGE_RPATCH)
            rp_static();
        else if (m == M_PATCH)
            pf_static();
        else
            pnl_static(m == M_OSC ? "COMPLEX OSCILLATOR" : m == M_ENV ? "ENVELOPE GENERATOR" : page == PAGE_MIX ?
                       "DUAL LOW PASS GATE" : page == PAGE_PERF ? "KEYBOARD" : page == PAGE_SETUP ? "SETTINGS" :
                       page == PAGE_MCLK ? "MASTER CLOCK" : m == M_PERF ? "ARPEGGIATOR" :
                       page == PAGE_PATTERN ? "PATTERN SEQUENCER" :
                       m == M_SEQ ? "FIVE STAGE SEQUENCER" : m == M_RVB ?
                       "SPRING REVERB" : page == PAGE_PULSE ? "PULSER" : "SOURCE OF UNCERTAINTY",
                       m != M_PULSE ? C_BLUE : page == PAGE_PULSE ? C_RED : C_GREEN);
    }
    header_text(t);
    if (all || (!text_same(t, scr.hdr) && now - scr.hdr_at >= AREA_MS)) {
        text_set(scr.hdr, t);
        scr.hdr_at = now;
        pnl_header_draw();
    }
    if (m != M_PATCH)
        pnl_footer(all);
    if (page != PAGE_RPATCH)                  /* (RANDOM PATCH: its strip, not the sliders) */
        pnl_sliders(all);
    if (m == M_PATCH) {                       /* the field (both views); RANDOM PATCH's strip */
        pf_box(now, all);
        if (page == PAGE_RPATCH)
            rp_strip(now, all);
    } else if (m == M_HOME) {                   /* the band; the display of the page shown */
        hm_band(all);
        if (page == PAGE_HOME)
            hm_box(now, all);
        else if (page == PAGE_STORE)
            ps_box(now, all);
        else if (page == PAGE_MACRO)
            pm_box(now, all);
        else
            ex_box(now, all);
    } else if (m == M_OSC)
        scope(now, all);
    else if (m == M_ENV)
        env_box(now, all);
    else if (page == PAGE_MIX)
        lpg_box(now, all);
    else if (page == PAGE_PERF)
        kb_box(now, all);
    else if (page == PAGE_SETUP)
        st_box(now, all);
    else if (page == PAGE_MCLK)
        mc_box(now, all);
    else if (m == M_PERF)
        ck_box(now, all);
    else if (page == PAGE_PATTERN)
        ptn_box(now, all);
    else if (m == M_SEQ)
        seq_box(now, all);
    else if (m == M_RVB)
        rvb_box(now, all);
    else if (page == PAGE_PULSE)
        pulse_box(now, all);
    else
        rnd_box(now, all);
}

void app_ui_init(void)
{
    touch_on(1);                             /* velocity and pressure: the keys' readings on */
    lcd_fill(0, 0, 240, 240, C_ALU);
    scr.page = 0xFFu;                        /* everything at the first frame */
    ui.act_at = plat_ms();                   /* VOLTAGE ART: its 30 s from the boot's screen, not from the clock's 0 */
    ba_begin();                              /* BOOT ART: at a boot (once a run) */
}

void app_frame(void)
{
    uint32_t now = plat_ms();
    input();
    {                                        /* SAVE AS just shown starts from the preset in use */
        static uint8_t was = 0xFFu;
        if (page != was && page == PAGE_STORE && !ps_opened)   /* (SAVE AS: from the preset in use) */
            ps_begin(PSC_PRESET);
        ps_opened = 0;
        was = page;
    }
    prm_sync();                              /* the knobs' steps into the bases, the macros onto them */
    pr_track();                              /* EDITED */
    pr_guard_frame(now);                     /* the edits' warning: ready, cancelled, gone */
    pn_frame(now);                           /* the pattern bank: a load taken; PATTERN's warning */
    rp_frame(now);                           /* RANDOM PATCH: other hands' edits taken, EVOLVE, the glides */
    if (po_on && (acts_other(PG_ENCS) != po_mark || (int32_t)(po_until - now) <= 0)) {
        po_on = 0;                           /* PRESET's overlay: another control (it has acted), or its time out */
        scr_again();
    }
    ptn_flags();                             /* the pattern: a take's end, said */
    va_frame(now);                           /* VOLTAGE ART: comes after 30 s of hands off, goes at the hands' first */
    speak();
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
    if (ui.msg_until && now >= ui.msg_until)
        ui.msg_until = 0;
    screen(now);
}

/* ------------------------------------------------------------ companion --- */
/* the computer's side (fm1.toml companion = true: docs/COMPANION.md): the saved settings are a file a page can
 * download and send back (app.h APP_FILE_OBJS); the platform checks a file whole before it saves it */
int app_file_busy(void) { return ptn_busy(); }   /* (a file waits while the pattern plays or records: no flash then) */
void app_file_changed(uint32_t obj)      /* the computer replaced the settings: use them */
{
    if (obj != OBJ_SETTINGS)
        return;
    settings_load();
    set_dirty = 0;
    ui.redraw = 1;
}

#ifdef PLAT_HOST
/* FACTORY COLLECTION 01's checks (the host's): preset n as the collection stores it, against the instrument's rules.
 * Each issue counted: a name not 1..12 of the faces' characters, or another preset's; a parameter past its range; a cord
 * out of the matrix; a macro's target that is not a macro's, a depth of 0; an assignment with nothing to move (its
 * module off in that preset: the pulser's PERIOD with the pulser off, random amounts with nothing drawing, the stages'
 * amounts with the stages still, GLIDE with portamento off, the spring's DECAY / DAMP with no reverb anywhere, the
 * envelope's times with nothing following it, PW without the pulse wave, PITMOD without a slow free modulator, LEVEL2
 * with channel 2 below hearing, RATIO with nothing tracking it); one whose last fifth of travel moves nothing (the
 * target at its end before 80 %). fc_why: the last issue's preset and kind (tests: what failed) */
static int32_t fc_why;
static int fc_v(const easel_preset_t *p, int32_t q) { return p->p[q]; }
static int fc_has_cord(const easel_preset_t *p, int src, int dst)   /* (-1: any) */
{
    int32_t i;
    for (i = 0; i < (int32_t)EASEL_PR_CORDS; i++)
        if (p->cord[i].state == PAT_ON && (src < 0 || p->cord[i].src == src) && (dst < 0 || p->cord[i].dst == dst))
            return 1;
    return 0;
}
static int fc_macro_on(const easel_preset_t *p, int32_t q)   /* a macro moves q */
{
    int32_t m, k;
    for (m = 0; m < (int32_t)MACROS; m++)
        for (k = 0; k < (int32_t)MSLOTS; k++)
            if (p->as[m][k].target == q + 1)
                return 1;
    return 0;
}
static int fc_alive(const easel_preset_t *p, int32_t q)   /* 1: moving q is heard in this preset */
{
    int pulser = fc_v(p, Q_PULSE) != EASEL_PULSER_OFF, seq = fc_v(p, Q_SADV) != ADV_OFF;
    int rt = fc_v(p, Q_RTRIG), draws = rt == TRIG_KEYS || rt == TRIG_BOTH || (rt == TRIG_PULSE && pulser) ||
                                       (rt == TRIG_SEQ && seq);
    int freeslow = fc_v(p, Q_MMODE) == MODE_FREE && fc_v(p, Q_MNOTE) < 20;   /* (under ~ 26 Hz) */
    int env = (fc_v(p, Q_LPG1) != LPG_OFF && fc_v(p, Q_SRC1) == SRC_ENV) ||
              (fc_v(p, Q_LEV2) > 0 && fc_v(p, Q_SRC2) == SRC_ENV) || fc_has_cord(p, EASEL_MX_SRC_ENV, -1);
    switch (q) {
    case Q_PER:    return pulser;
    case Q_RPIT:
    case Q_RTIM:   return draws;
    case Q_SPIT:
    case Q_STIM:   return seq;
    case Q_GLIDE:  return fc_v(p, Q_PORTA) != PORTA_OFF;
    case Q_RDEC:
    case Q_DAMP:   return fc_v(p, Q_RVB) > 0 || fc_macro_on(p, Q_RVB);
    case Q_ATK:
    case Q_DEC:    return env;
    case Q_PW:     return p->wave == EASEL_WAVE_PULSE;
    case Q_PITMOD: return freeslow;
    case Q_LEV2:   return !freeslow;
    case Q_RATIO:  return fc_v(p, Q_MMODE) == MODE_TRACK && (fc_v(p, Q_PM) > 0 || fc_v(p, Q_AM) > 0 || fc_v(p, Q_LEV2) > 0 ||
                          fc_v(p, Q_TIMMOD) > 0 || fc_macro_on(p, Q_PM) || fc_macro_on(p, Q_AM) ||
                          fc_has_cord(p, -1, EASEL_MX_DST_PM) || fc_has_cord(p, -1, EASEL_MX_DST_AM));
    default:       return 1;
    }
}
static int32_t fc_audit(int32_t n)
{
    static easel_preset_t a, b;
    int32_t i, j, k, bad = 0, len = 0;
    if (n < 0 || n >= FACT_N)
        return 1;
    pr_fc_preset(n, &a);
    for (i = 0; FC[n].name[i]; i++, len++)
        if (!((FC[n].name[i] >= 'A' && FC[n].name[i] <= 'Z') || (FC[n].name[i] >= '0' && FC[n].name[i] <= '9') ||
              FC[n].name[i] == ' '))
            bad++, fc_why = n * 100 + 1;
    if (len < 1 || len > (int32_t)EASEL_PR_NAME_MAX || FC[n].name[0] == ' ' || FC[n].name[len - 1] == ' ')
        bad++, fc_why = n * 100 + 1;
    for (j = 0; j < FACT_N; j++)
        if (j != n && text_same(FC[j].name, FC[n].name))
            bad++, fc_why = n * 100 + 2;
    for (i = 0; i < (int32_t)(sizeof FC[n].p / sizeof FC[n].p[0]) && FC[n].p[i].q; i++) {
        int32_t q = FC[n].p[i].q - 1, v = FC[n].p[i].v;
        if (q >= PRM_N || v < prm_lo(q) || v > prm_hi(q))
            bad++, fc_why = n * 100 + 3;
    }
    if (FC[n].wave >= WAVES)
        bad++, fc_why = n * 100 + 3;
    for (i = 0; i < (int32_t)(sizeof FC[n].c / sizeof FC[n].c[0]) && FC[n].c[i].s; i++)
        if (FC[n].c[i].s - 1 >= EASEL_MX_SRC_COUNT || FC[n].c[i].d >= EASEL_MX_DST_COUNT || !FC[n].c[i].depth ||
            FC[n].c[i].depth < -100 || FC[n].c[i].depth > 100)
            bad++, fc_why = n * 100 + 4;
    for (i = 0; i < (int32_t)MACROS; i++) {
        int any = 0;
        for (k = 0; k < (int32_t)MSLOTS; k++) {
            int32_t t = a.as[i][k].target, d = a.as[i][k].depth, q, span, base, end;
            if (!t)
                continue;
            any = 1;
            q = t - 1;
            if (q >= PRM_N || !PRM_T[q].name || !d || d < -100 || d > 100) {
                bad++, fc_why = n * 100 + 5;
                continue;
            }
            if (!fc_alive(&a, q))
                bad++, fc_why = n * 100 + 6;
            span = prm_hi(q) - prm_lo(q);
            base = prm_clamp(q, a.p[q]);
            end = base + d * span * 80 / 10000;   /* at 80 % */
            if ((d > 0 && end >= prm_hi(q) && base + d * span / 100 > prm_hi(q)) ||
                (d < 0 && end <= prm_lo(q) && base + d * span / 100 < prm_lo(q)))
                bad++, fc_why = n * 100 + 7;
        }
        if (!any || a.mpos[i] > 100)
            bad++, fc_why = n * 100 + 8;
    }
    (void)b;
    return bad;
}

/* the presets' tests: damage what is stored, as a failing flash or another firmware would (the store's own CRC and
 * A/B copies are fm1-base's: these reach past them, to the app's own checks). pr_damage_rec U BYTE: user preset U's
 * record (1..64), one byte flipped, its CRC left; pr_newer_rec U: its version made newer (its CRC made right);
 * pr_damage_bank B: bank B's header (0..4); pr_damage_state: the state's last byte; pr_rescan: the flash read again */
static uint32_t hx_mark[13];
int app_host_cmd(const char *cmd, const char *a, const char *b, const char *c, const char *d)
{
    int n;
    (void)c, (void)d;
    if (!strcmp(cmd, "rp_seed")) {              /* rp_seed N: RANDOM PATCH's generator from N at its next first
                                                 * operation (0: from the clock, as the device's) */
        host_rp_seed = (uint32_t)strtoul(a, 0, 0);
        rp_seeded = 0;
        return 1;
    }
    if (!strcmp(cmd, "boot_art")) {             /* boot_art on | off | seed N: BOOT ART at the boots to come (the host:
                                                 * off unless asked, the tests' boots as ever), its seed (a device's
                                                 * comes from the RAM, MASTER and the clock) */
        if (!strcmp(a, "on"))
            host_ba_on = 1;
        else if (!strcmp(a, "off"))
            host_ba_on = 0;
        else if (!strcmp(a, "seed"))
            host_ba_seed = (uint32_t)strtoul(b, 0, 0);
        else
            return 0;
        return 1;
    }
    if (!strcmp(cmd, "clk_legacy")) {           /* clk_legacy 1 | 0: SYNC MIDI / INT as before task 07 (the source MIDI
                                                 * and the three engines on the clock, the pulser on the ARP's DIVISION /
                                                 * the source INT and the three FREE), done where a knob's turn is (the
                                                 * main loop's next input pass): the scripts written for the one SYNC */
        host_clk_legacy = (int8_t)(atoi(a) ? 1 : 0);
        return 1;
    }
    if (!strcmp(cmd, "clk_mark")) {             /* clk_mark: the timing record's counts and distances from here */
        hx_mark_clk();
        return 1;
    }
    if (!strcmp(cmd, "clk_log")) {              /* clk_log dump: each engine's events since the last dump (tick, arp,
                                                 * pul, ptn: the sample of each, since boot), printed; then forgotten */
        uint32_t i, n0 = hx_log_n < HX_LOG_N ? hx_log_n : HX_LOG_N;
        static const char *const K[4] = {"tick", "arp", "pul", "ptn"};
        if (strcmp(a, "dump"))
            return 0;
        for (i = 0; i < n0; i++)
            printf("clk_log %s %u\n", K[hx_log[i] >> 30], (unsigned)(hx_log[i] & 0x3FFFFFFFu));
        printf("clk_log end %u%s\n", (unsigned)n0, hx_log_n > HX_LOG_N ? " (full: later ones dropped)" : "");
        hx_log_n = 0;
        return 1;
    }
    if (!strcmp(cmd, "act_skew")) {             /* act_skew MS: the hands' acts stamped MS ms past the clock, as the
                                                 * device's clock can tick while input() runs (0: as the host) */
        host_act_skew = (uint32_t)atoi(a);
        return 1;
    }
    if (!strcmp(cmd, "pr_damage_rec") || !strcmp(cmd, "pr_newer_rec")) {
        int u = atoi(a) - 1, bk = u / (int)EASEL_PR_PER_BANK;
        uint8_t *r;
        if (u < 0 || u >= USER_N || (n = plat_store_load(OBJ_BANK0 + (uint32_t)bk, pr_buf, sizeof pr_buf)) < 0)
            return 1;
        r = easel_pr_bank_rec(pr_buf, (uint32_t)(u % (int)EASEL_PR_PER_BANK));
        if (cmd[3] == 'd')
            r[atoi(b) % (int)EASEL_PR_REC] ^= 0x04u;
        else {
            uint32_t crc;
            r[2] = (uint8_t)(EASEL_PR_VERSION + 1u);
            crc = easel_pr_crc32(r, EASEL_PR_BODY);
            r[256] = (uint8_t)crc, r[257] = (uint8_t)(crc >> 8), r[258] = (uint8_t)(crc >> 16), r[259] = (uint8_t)(crc >> 24);
        }
        plat_store_save(OBJ_BANK0 + (uint32_t)bk, pr_buf, (uint32_t)n);
        return 1;
    }
    if (!strcmp(cmd, "pn_damage") || !strcmp(cmd, "pn_newer")) {   /* (task 08) pn_damage SLOT (1..64): a byte of its
                                                 * record flipped (its CRC: damaged); pn_newer BANK (0..7): its header a
                                                 * newer version's, its CRC right (refused) */
        int u = atoi(a) - 1, bk = !strcmp(cmd, "pn_newer") ? atoi(a) : u / (int)EASEL_PB_PER_BANK;
        if (bk < 0 || bk >= PN_BANKS || (n = plat_store_load(OBJ_PBANK0 + (uint32_t)bk, pr_buf, sizeof pr_buf)) < 0)
            return 1;
        if (cmd[3] == 'd' && u >= 0 && u < PN_N)
            pr_buf[EASEL_PB_HEAD + (uint32_t)(u % (int)EASEL_PB_PER_BANK) * EASEL_PB_SLOT + 12u] ^= 0x04u;
        else if (cmd[3] == 'n') {
            uint32_t crc;
            pr_buf[4] = (uint8_t)(EASEL_PB_VERSION + 1u);
            crc = easel_pr_crc32(pr_buf, 12);
            pr_buf[12] = (uint8_t)crc, pr_buf[13] = (uint8_t)(crc >> 8), pr_buf[14] = (uint8_t)(crc >> 16);
            pr_buf[15] = (uint8_t)(crc >> 24);
        }
        plat_store_save(OBJ_PBANK0 + (uint32_t)bk, pr_buf, (uint32_t)n);
        return 1;
    }
    if (!strcmp(cmd, "pn_rescan")) {          /* the bank's slots read again (after pn_damage) */
        pn_scan();
        return 1;
    }
    if (!strcmp(cmd, "pr_damage_bank")) {
        int bk = atoi(a);
        if (bk >= 0 && bk < USER_BANKS && (n = plat_store_load(OBJ_BANK0 + (uint32_t)bk, pr_buf, sizeof pr_buf)) > 0) {
            pr_buf[5] ^= 0x40u;
            plat_store_save(OBJ_BANK0 + (uint32_t)bk, pr_buf, (uint32_t)n);
        }
        return 1;
    }
    if (!strcmp(cmd, "factory")) {              /* factory collection | fixtures: what the factory slots hold (the
                                                 * TEST fixtures: the tests' default); the preset in use stays as it is */
        if (!strcmp(a, "collection"))
            pr_fixtures = 0;
        else if (!strcmp(a, "fixtures"))
            pr_fixtures = 1;
        else
            return 0;
        return 1;
    }
    if (!strcmp(cmd, "panic")) {                /* app_panic, as the platform calls it (before an update, a restart, a
                                                 * backup's restore: the main loop's context) */
        app_panic();
        return 1;
    }
    if (!strcmp(cmd, "ptn_damage")) {           /* the pattern's record damaged past the store's CRC (written back whole):
                                                 * order (the second note over the first; one note: past 64 steps),
                                                 * version, count (65 notes), short (cut), note (200), steps (0) */
        static uint8_t pb[EASEL_PAT_REC_MAX + PN_TRAIL];
        int k;                                /* (the record's own length: its slot's trailer after it, task 08) */
        n = plat_store_load(OBJ_PATTERN, pb, sizeof pb);
        if (n < (int)EASEL_PAT_REC_HEAD)
            return 0;
        k = (int)EASEL_PAT_REC_HEAD + 6 * pb[9];
        k = k < n ? k : n;
        if (!strcmp(a, "order") && k >= (int)EASEL_PAT_REC_HEAD + 12)
            pb[EASEL_PAT_REC_HEAD + 6] = 0, pb[EASEL_PAT_REC_HEAD + 7] = 0;
        else if (!strcmp(a, "order") && k >= (int)EASEL_PAT_REC_HEAD + 6)
            pb[EASEL_PAT_REC_HEAD + 2] = 0xFF, pb[EASEL_PAT_REC_HEAD + 3] = 0xFF;
        else if (!strcmp(a, "version"))
            pb[4] = 9;
        else if (!strcmp(a, "count"))
            pb[9] = 65;
        else if (!strcmp(a, "short"))
            n = (int)EASEL_PAT_REC_HEAD + 3;
        else if (!strcmp(a, "note") && k >= (int)EASEL_PAT_REC_HEAD + 6)
            pb[EASEL_PAT_REC_HEAD + 4] = 200;
        else if (!strcmp(a, "steps"))
            pb[8] = 0;
        else
            return 0;
        plat_store_save(OBJ_PATTERN, pb, (uint32_t)n);
        return 1;
    }
    if (!strcmp(cmd, "pr_damage_state")) {
        if ((n = plat_store_load(OBJ_PSTATE, pst_buf, sizeof pst_buf)) > 0) {
            pst_buf[n - 1] ^= 0x01u;
            plat_store_save(OBJ_PSTATE, pst_buf, (uint32_t)n);
        }
        return 1;
    }
    if (!strcmp(cmd, "set_foreign")) {       /* set_foreign OCT WAVE: another firmware's settings record (the
                                              * template's magic, TPL1) in the flash, as an earlier firmware leaves it */
        settings_t f = set;
        f.magic = SET_MAGIC_TPL;
        f.octave = (int8_t)atoi(a);
        f.wave = (uint8_t)atoi(b);
        plat_store_save(OBJ_SETTINGS, &f, sizeof f);
        return 1;
    }
    if (!strcmp(cmd, "pstate_erase")) {       /* pstate_erase: no EASEL state in the flash (as before any SAVE) */
        plat_store_save(OBJ_PSTATE, pst_buf, 0);
        return 1;
    }
    if (!strcmp(cmd, "pr_rescan")) {
        pr_scan();
        return 1;
    }
    if (!strcmp(cmd, "mark")) {               /* mark: the draws, the pulser's firings, the sequencer's steps now
                                               * (expect rnd_since, pulses_since, steps_since: how many after) */
        hx_mark[0] = rnd.count;
        hx_mark[1] = pulser.count;
        hx_mark[2] = seq.steps;
        hx_mark[3] = va_frames;               /* (and VOLTAGE ART's pictures: va_frames_since) */
        hx_mark[4] = ptn_strikes;             /* (the pattern's strikes, the hands' note-ons: ptn_strikes_since, ...) */
        hx_mark[5] = man_ons;
        hx_mark[6] = arp_steps;               /* (the arpeggiator's steps: arp_steps_since) */
        hx_mark[7] = va_vt;                   /* (UNCERTAINTY's motion clock: va_vt_since) */
        hx_mark[8] = rp_events;               /* (RANDOM PATCH's EVOLVE events: rp_events_since) */
        hx_mark[9] = rp_steps;                /* (its glide steps written: rp_steps_since) */
        host_rp_jump = host_rp_dups = 0;      /* (its pairs' changes: rp_jump, rp_dups) */
        hx_mark[10] = scr.n_pf;               /* (the patch field: drawn whole, its rows only, its pixels: pf_*_since) */
        hx_mark[11] = scr.n_pfa;
        hx_mark[12] = scr.pf_px;
        return 1;
    }
    if (!strcmp(cmd, "mut_seed")) {           /* mut_seed N: MUTATE's generator from N (reproducible variations) */
        easel_mut_seed(&ex_rng, (uint32_t)strtoul(a, 0, 0));
        return 1;
    }
    return 0;
}

/* a simulated power-on: what the app's RAM held goes back to its power-on values (the flash stays: the store), then
 * the platform runs app_init and app_ui_init again */
void app_host_reboot(void)
{
    int32_t i;
    for (i = 0; i < PRM_N && prm_booted; i++)
        *PRM_T[i].v = prm_boot[i];
    for (i = 0; i < (int32_t)EASEL_MX_SLOTS; i++) {
        pat_src[i] = pat_dst[i] = pat_depth[i] = 0;
        pat_state[i] = PAT_EMPTY;
        pat_had_src[i] = pat_had_dst[i] = pat_had_depth[i] = 0;
        pat_had_state[i] = PAT_EMPTY;
    }
    for (i = 0; i < (int32_t)EASEL_SEQ_STAGES; i++)
        seq_pulse_on[i] = 1;
    for (i = 0; i < (int32_t)MACROS; i++)
        mac_pos[i] = 0;
    pr_seed = RND_SEED;
    rnd_seed_req = 0;
    page = PAGE_HOME;
    pat_sel = seq_sel = 0;
    drone_on = 0;
    voice_note = -1;
    kev_head = kev_tail = 0;
    memset(&ui, 0, sizeof ui);
    pp_kind = pp_num = ps_to = ps_cur = pm_mac = pm_slot = 0;
    ps_confirm = 0;
    ps_ctx = ps_act = ps_opened = 0;          /* (task 08) SAVE AS, the pattern bank, PATTERN RECALL: as at power-on */
    ps_links = 0;
    pn_cur = pn_next = 0;
    pn_clean = pn_next_clean = 0;
    pn_g = PG_IDLE;
    pn_crc_at = 0xFFFFFFFFu;
    pn_last_rc = pn_writes = 0;
    ptn_swap = 0;
    po_link_st = 0;
    memset(st_writes, 0, sizeof st_writes);
    pg_state = PG_IDLE;
    po_on = 0;
    pr_writes = pr_last_rc = 0;
    {                                         /* each module's button: its first page again */
        static const uint8_t FIRST[MODULES] = {PAGE_OSC, PAGE_ENV, PAGE_MIX, PAGE_PULSE, PAGE_SEQ, PAGE_RVB, PAGE_CLOCK,
                                               PAGE_PATCH, PAGE_HOME};
        int32_t m;
        for (m = 0; m < MODULES; m++)
            mod_last[m] = FIRST[m];
    }
    va_on = va_preview_req = 0;               /* VOLTAGE ART: down, its capture idle, no draws yet (the RAM's, as the
                                              * device's at power-on) */
    va_state = VA_IDLE;
    va_node_n = va_nseq = va_seen = va_rlast = va_vt = 0;
    va_cyc = 2.5f;
    va_gain = 1.0f;
    va_xy_k = 1.0f;
    ba_on = ba_done = 0;                      /* BOOT ART: at the next boot again */
    rp_evolving = rp_have_back = rp_arm = rp_seeded = 0;   /* RANDOM PATCH: RAM only (EVOLVE off at power-on) */
    rp_extern = 1;
    rp_prof = 0;
    rp_int = 50;
    rp_rate = 3;
    rp_pin = rp_ops = rp_events = rp_changes = rp_steps = 0;
    memset(rp_w, 0, sizeof rp_w);
    memset(rp_tgt, 0, sizeof rp_tgt);
    ex_have = ex_arm = 0;                     /* EXPERIMENT: RAM only, gone at power-off */
    ex_amount = 30;
    ex_count = ex_last = 0;
    ex_takes = ex_recalls = 0;
    easel_mut_seed(&ex_rng, 0x6D757461u);
    rnd_freeze = 0;
    ptn_state = PS_STOP;                      /* the pattern sequencer: stopped, nothing asked (app_init reads it) */
    ptn_req = ptn_pend = ptn_flag = ptn_panic = 0;
    ptn_note = -1;
    ptn_stepping = ptn_clr = 0;
    ptn_cur = 0;
    ptn_urev = ptn_arev = ptn_saved = 0;
    ptn_rem = 0;
    ptn_mf = ptn_mticks = 0;
    ptn_mstart = 0;
    ptn_pos = ptn_rec_at = 0;
    ptn_rec_top = -1;
    ptn_strikes = 0;
    ptn_wrote = 0;
    easel_pat_play_start(&ptn_pl, 0);
}

/* the pattern sequencer's checks (ptn_*): state (PS_*: 0 STOP 1 PLAY 2 ARM 3 REC), stepping, cur (the STEP cursor),
 * n, steps, mode, div, bpm, note (sounding, -1), pos_step, pos_sub (the player's, in sub-ticks), loops, strikes,
 * dirty, wrote (the last save's result), clr (the clear's question), tN / lenN / noteN / velN (note N, from 0) */
static int ptn_expect(const char *w, int *got)
{
    static const char *const F[4] = {"t", "len", "note", "vel"};
    int f;
    if (!strcmp(w, "state")) *got = ptn_state;
    else if (!strcmp(w, "stepping")) *got = ptn_stepping;
    else if (!strcmp(w, "cur")) *got = (int)ptn_cur;
    else if (!strcmp(w, "n")) *got = pat.n;
    else if (!strcmp(w, "steps")) *got = pat.steps;
    else if (!strcmp(w, "mode")) *got = ptn_mode_i;
    else if (!strcmp(w, "div")) *got = ptn_div_i;
    else if (!strcmp(w, "bpm")) *got = ptn_bpm;
    else if (!strcmp(w, "note")) *got = ptn_note;
    else if (!strcmp(w, "pos_step")) *got = (int)(ptn_pos / EASEL_PAT_POS_STEP);
    else if (!strcmp(w, "pos_sub")) *got = (int)(ptn_pos / EASEL_PAT_POS_SUB);
    else if (!strcmp(w, "loops")) *got = (int)ptn_pl.loops;
    else if (!strcmp(w, "strikes")) *got = (int)ptn_strikes;
    else if (!strcmp(w, "dirty")) *got = ptn_dirty();
    else if (!strcmp(w, "wrote")) *got = ptn_wrote;
    else if (!strcmp(w, "clr")) *got = ptn_clr;
    else if (!strcmp(w, "cued")) *got = ptn_cued;
    else if (!strcmp(w, "mlost")) *got = ptn_mlost;
    else if (!strcmp(w, "file_busy")) *got = app_file_busy();   /* the companion's writes wait (device/companion.c) */
    else {
        for (f = 0; f < 4; f++) {
            size_t l = strlen(F[f]);
            if (!strncmp(w, F[f], l) && w[l] >= '0' && w[l] <= '9') {
                int i = atoi(w + l);
                if (i < 0 || i >= pat.n)
                    *got = -1;
                else
                    *got = f == 0 ? pat.ev[i].t : f == 1 ? pat.ev[i].len : f == 2 ? pat.ev[i].note : pat.ev[i].vel;
                return 1;
            }
        }
        return 0;
    }
    return 1;
}

int app_expect(const char *what, int *got)
{
    if (!strncmp(what, "ptn_", 4) && ptn_expect(what + 4, got))   /* the pattern sequencer's */
        return 1;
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
    else if (!strcmp(what, "page"))          /* PAGE_*: 0 OSC, 1 ENV .. 13 HOME */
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
    else if (!strcmp(what, "arp_bpm"))       /* ARP / CLOCK K4: the arpeggiator's own tempo */
        *got = arp_bpm;
    else if (!strcmp(what, "arp_steps"))     /* the arpeggiator's steps since boot (its first notes included) */
        *got = (int)arp_steps;
    else if (!strcmp(what, "arp_steps_since"))   /* since "mark" */
        *got = (int)(arp_steps - hx_mark[6]);
    else if (!strcmp(what, "sync"))          /* the master's SOURCE: 0 internal, 1 MIDI (SYNC before task 07) */
        *got = sync_i;
    else if (!strcmp(what, "arp_sync"))      /* task 07: each engine's sync, 0 FREE, 1 CLOCK */
        *got = arp_sync;
    else if (!strcmp(what, "ptn_sync"))
        *got = ptn_sync;
    else if (!strcmp(what, "pul_sync"))
        *got = pul_sync;
    else if (!strcmp(what, "pul_div"))       /* the pulser's division on the clock: 0 the ARP's, 1.. its own */
        *got = pul_div;
    else if (!strcmp(what, "pul_div24"))     /* and in ticks */
        *got = (int)pul_div24();
    else if (!strcmp(what, "mclk_bpm"))      /* CLOCK's TEMPO */
        *got = mclk_bpm;
    else if (!strcmp(what, "mclk_ticks"))    /* the master's ticks since boot */
        *got = (int)mc_ticks;
    else if (!strcmp(what, "mclk_beats"))    /* quarters begun since boot */
        *got = (int)mc_beats;
    else if (!strcmp(what, "mclk_ph"))       /* the next tick's place in its quarter */
        *got = mc_ph;
    else if (!strcmp(what, "clk_lost"))      /* MIDI: running, no tick for three ticks' time */
        *got = clk_lost;
    else if (!strncmp(what, "n_", 2) || !strncmp(what, "omin_", 5) || !strncmp(what, "omax_", 5)) {
        /* the timing record since clk_mark: n_tick, n_arp, n_pul, n_ptn (counts); omin_ / omax_ arp, pul, ptn (each one's
         * least and most distance from the master's last tick, samples) */
        const char *w = what + (what[0] == 'n' ? 2 : 5);
        uint32_t k = !strcmp(w, "tick") ? 0u : !strcmp(w, "arp") ? 1u : !strcmp(w, "pul") ? 2u : !strcmp(w, "ptn") ? 3u : 9u;
        if (k > 3u)
            return 0;
        *got = what[0] == 'n' ? (int)(hx_cnt[k] - hx_cnt0[k]) : what[1] == 'm' && what[2] == 'i' ? hx_omin[k] : hx_omax[k];
    }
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
    else if (!strcmp(what, "module"))        /* M_*: 0 OSC 1 ENV 2 MIX 3 PULSE 4 SEQ 5 RVB 6 PERF 7 PATCH 8 HOME */
        *got = (int)module_of(page);
    else if (!strcmp(what, "scope_caps"))    /* captures the audio interrupt completed */
        *got = (int)sc_caps;
    else if (!strcmp(what, "scope_frames"))  /* pictures drawn (the empty window included) */
        *got = (int)scr.n_scope;
    else if (!strcmp(what, "scope_state"))   /* SC_IDLE, SC_REQ, SC_RUN, SC_READY */
        *got = sc_state;
    else if (!strcmp(what, "scope_dec"))     /* the last picture: samples per point, its period and trigger (x 100) */
        *got = (int)scr.sc_last_dec;
    else if (!strcmp(what, "scope_per100"))
        *got = scr.sc_last_per100;
    else if (!strcmp(what, "scope_k0_100"))
        *got = scr.sc_last_k0_100;
    else if (!strcmp(what, "ui_px"))         /* pixels sent to the panel since boot, / 1000 */
        *got = (int)(scr.px / 1000u);
    else if (!strcmp(what, "ui_full"))       /* whole-screen redraws (a page change) */
        *got = (int)scr.n_full;
    else if (!strcmp(what, "ui_hdr"))        /* each region drawn */
        *got = (int)scr.n_hdr;
    else if (!strcmp(what, "ui_lab"))
        *got = (int)scr.n_lab;
    else if (!strcmp(what, "ui_area"))
        *got = (int)scr.n_area;
    else if (!strcmp(what, "ui_tabs"))
        *got = (int)scr.n_tabs;
    else if (!strcmp(what, "ui_box"))        /* ENV / LPG displays drawn */
        *got = (int)scr.n_box;
    else if (!strcmp(what, "po_on"))         /* PRESET's overlay up; the edits' warning: 0 none, 1 ARMED, 2 READY */
        *got = po_on;
    else if (!strcmp(what, "pg_state"))
        *got = pg_state;
    else if (!strcmp(what, "led_mask"))      /* the buttons lit (bit B_*), as handed to plat_leds; led_NAME: one of them */
        *got = (int)ui.led_mask;
    else if (!strncmp(what, "led_", 4))
    {
        int b;
        for (b = 0; b < NB && strcmp(what + 4, BTN_NAME[b]); b++)
            ;
        if (b >= NB)
            return 0;
        *got = (int)(ui.led_mask >> b & 1u);
    }
    else if (!strcmp(what, "settings_legacy"))   /* the record found at boot was the template's magic (TPL1) */
        *got = settings_legacy;
    else if (!strcmp(what, "set_magic_easel"))   /* the settings in RAM are EASEL's (EAS1) */
        *got = set.magic == SET_MAGIC;
    else if (!strcmp(what, "va_on"))         /* VOLTAGE ART: up; the visualiser set (0 SCOPE 1 XY 2 RANDOM 3 ART 4 OFF);
                                              * times up, plots drawn, their pixels / 100 (the header, caption too),
                                              * pixels the shapes tested / 1000; draws seen; ms since the hands */
        *got = va_on;
    else if (!strcmp(what, "va_mode"))
        *got = set.va;
    else if (!strcmp(what, "va_starts"))
        *got = (int)va_starts;
    else if (!strcmp(what, "va_frames"))
        *got = (int)va_frames;
    else if (!strcmp(what, "va_px100"))
        *got = (int)(va_px / 100u);
    else if (!strcmp(what, "va_evals_k"))
        *got = (int)(va_evals / 1000u);
    else if (!strcmp(what, "va_nodes"))
        *got = (int)va_node_n;
    else if (!strcmp(what, "va_caps"))
        *got = (int)va_caps;
    else if (!strcmp(what, "va_cyc10"))      /* OSCILLOSCOPE: the main's cycles shown x 10; the scale x 10 */
        *got = (int)(va_cyc * 10.0f + 0.5f);
    else if (!strcmp(what, "va_gain10"))
        *got = (int)(va_gain * 10.0f + 0.5f);
    else if (!strcmp(what, "va_turns"))      /* its turning points in the last picture */
        *got = (int)va_turns;
    else if (!strcmp(what, "va_xy_div"))     /* LISSAJOUS: the window's share, 1 / this; the path's length (px) */
        *got = (int)(1.0f / va_xy_k + 0.5f);
    else if (!strcmp(what, "va_xy_len"))
        *got = (int)va_xy_len;
    else if (!strcmp(what, "rp_prof"))       /* RANDOM PATCH: profile 0.., intensity, rate, EVOLVE on */
        *got = rp_prof;
    else if (!strcmp(what, "rp_int"))
        *got = rp_int;
    else if (!strcmp(what, "rp_rate"))
        *got = rp_rate;
    else if (!strcmp(what, "rp_evolving"))
        *got = rp_evolving;
    else if (!strcmp(what, "rp_cords") || !strcmp(what, "rp_tcords") || !strcmp(what, "rp_valid") ||
             !strcmp(what, "rp_valid_prof") || !strcmp(what, "rp_moving") || !strcmp(what, "rp_crc") ||
             !strcmp(what, "rp_back_crc")) {  /* the table's cords in use; the targets'; the table valid (the matrix's
                                               * rules); the targets within the profile's caps too; cords still
                                               * gliding; the table's CRC (16 bits); RESTORE's */
        static easel_pr_cord_t c[EASEL_PR_CORDS];
        uint32_t k, n = 0;
        for (k = 0; k < EASEL_PR_CORDS; k++)
            rp_read(k, &c[k]);
        if (!strcmp(what, "rp_cords"))
            *got = (int)easel_rp_count(c);
        else if (!strcmp(what, "rp_tcords"))
            *got = (int)easel_rp_count(rp_tgt);
        else if (!strcmp(what, "rp_valid"))
            *got = easel_rp_valid(c, EASEL_RP_PROFILES);
        else if (!strcmp(what, "rp_valid_prof"))
            *got = easel_rp_valid(rp_tgt, rp_prof);
        else if (!strcmp(what, "rp_moving")) {
            for (k = 0; k < EASEL_PR_CORDS; k++)
                n += !rp_same(&c[k], &rp_tgt[k]);
            *got = (int)n;
        } else
            *got = (int)(easel_pr_crc32((const uint8_t *)(what[3] == 'b' ? rp_back : c), sizeof c) & 0xFFFFu);
    } else if (!strcmp(what, "rp_back"))     /* RESTORE has a patch; the question waiting (1 RESTORE, 2 CLEAR) */
        *got = rp_have_back;
    else if (!strcmp(what, "rp_arm"))
        *got = rp_armed(plat_ms()) ? rp_arm : 0;
    else if (!strcmp(what, "rp_pins"))       /* cords held (edited by hand while EVOLVE ran) */
        *got = (int)__builtin_popcount(rp_pin);
    else if (!strcmp(what, "rp_jump"))       /* since "mark": the largest change of a pair as the matrix hears it in a
                                              * frame past the glide's step (pitch aside), %: 0 every change glides */
        *got = (int)host_rp_jump;
    else if (!strcmp(what, "rp_dups"))       /* since "mark": frames with a pair in two slots (one of them unheard) */
        *got = (int)host_rp_dups;
    else if (!strcmp(what, "rp_still")) {    /* cords on a source standing still now (rp_activity under 20: heard
                                              * nowhere, however EVOLVE moves them), pitch aside */
        easel_rp_act_t a;
        uint32_t k;
        rp_activity(&a);
        *got = 0;
        for (k = 0; k < EASEL_PR_CORDS; k++)
            *got += pat_state[k] != PAT_EMPTY && pat_src[k] >= 0 && pat_src[k] < (int8_t)EASEL_MX_SRC_COUNT &&
                    pat_dst[k] != EASEL_MX_DST_PITCH && a.a[pat_src[k]] < 20u;
    }
    else if (!strcmp(what, "rp_homes_off")) { /* cords whose walk's centre is not their depth now */
        uint32_t k;
        *got = 0;
        for (k = 0; k < EASEL_PR_CORDS; k++)
            *got += pat_state[k] != PAT_EMPTY && rp.home[k] != pat_depth[k];
    }
    else if (!strcmp(what, "rp_ops"))        /* operations; EVOLVE's events; cords changed; glide steps written */
        *got = (int)rp_ops;
    else if (!strcmp(what, "rp_events"))
        *got = (int)rp_events;
    else if (!strcmp(what, "rp_changes"))
        *got = (int)rp_changes;
    else if (!strcmp(what, "rp_steps"))
        *got = (int)rp_steps;
    else if (!strcmp(what, "ba_on"))         /* BOOT ART up; its frames drawn; its pixels sent (k) */
        *got = ba_on;
    else if (!strcmp(what, "ba_frames"))
        *got = (int)ba_frames;
    else if (!strcmp(what, "ba_px_k"))
        *got = (int)(ba_px / 1000u);
    else if (!strcmp(what, "va_idle"))       /* the hands' idle time (hands_idle) */
        *got = (int)hands_idle(plat_ms());
    else if (!strcmp(what, "ex_have"))       /* EXPERIMENT: a snapshot there; the sound now is it; MUTATE's amount, */
        *got = ex_have;                      /* its mutations since, the last one's changes; FREEZE; takes, recalls */
    else if (!strcmp(what, "ex_same"))
        *got = ex_same();
    else if (!strcmp(what, "ex_amount"))
        *got = ex_amount;
    else if (!strcmp(what, "ex_count"))
        *got = ex_count;
    else if (!strcmp(what, "ex_last"))
        *got = ex_last;
    else if (!strcmp(what, "ex_takes"))
        *got = (int)ex_takes;
    else if (!strcmp(what, "ex_recalls"))
        *got = (int)ex_recalls;
    else if (!strcmp(what, "frozen"))
        *got = rnd_freeze;
    else if (!strcmp(what, "rnd_since"))     /* since "mark" */
        *got = (int)(rnd.count - hx_mark[0]);
    else if (!strcmp(what, "pulses_since"))
        *got = (int)(pulser.count - hx_mark[1]);
    else if (!strcmp(what, "steps_since"))
        *got = (int)(seq.steps - hx_mark[2]);
    else if (!strcmp(what, "ptn_strikes_since"))   /* the pattern's notes that struck, since "mark" */
        *got = (int)(ptn_strikes - hx_mark[4]);
    else if (!strcmp(what, "man_ons_since"))   /* the hands' note-ons (keys, MIDI), since "mark" */
        *got = (int)(man_ons - hx_mark[5]);
    else if (!strcmp(what, "strike_balance")) /* draws on KEYS since "mark" less (the pattern's strikes + the hands'
                                               * note-ons): 0 when each strike is one event's and no event struck
                                               * twice (ROUTE K1 KEYS, no arpeggio) */
        *got = (int)(rnd.count - hx_mark[0]) - (int)(ptn_strikes - hx_mark[4]) - (int)(man_ons - hx_mark[5]);
    else if (!strcmp(what, "va_frames_since"))
        *got = (int)(va_frames - hx_mark[3]);
    else if (!strcmp(what, "rp_events_since"))   /* RANDOM PATCH: EVOLVE's events since "mark" */
        *got = (int)(rp_events - hx_mark[8]);
    else if (!strcmp(what, "pf_full_since"))   /* the patch field since "mark": whole, rows only, pixels / 100 */
        *got = (int)(scr.n_pf - hx_mark[10]);
    else if (!strcmp(what, "pf_rows_since"))
        *got = (int)(scr.n_pfa - hx_mark[11]);
    else if (!strcmp(what, "pf_px_since"))
        *got = (int)((scr.pf_px - hx_mark[12]) / 100u);
    else if (!strcmp(what, "rp_steps_since"))    /* its glide steps written to the table since "mark" */
        *got = (int)(rp_steps - hx_mark[9]);
    else if (!strcmp(what, "va_vt_since"))   /* UNCERTAINTY's motion clock, ms since "mark" (still while frozen) */
        *got = (int)(va_vt - hx_mark[7]);
    else if (!strcmp(what, "ex_crc16"))      /* the sound now as a preset: its CRC's low 16 bits (the name aside) */
    {
        pr_capture(&pr_b, "");
        *got = (int)(pr_crc(&pr_b) & 0xFFFFu);
    }
    /* (task 08) the pattern bank: the pattern in use's slot (1..64, 0 NEW), the one on its way in, edited (from its
     * slot), not saved (a load would lose it), the warning on PATTERN (0, 1 ARMED, 2 READY), the last write's result,
     * writes made; a slot's state (pn_stN, 1..64: 0 ok 1 empty 2 damaged), LENGTH and notes; a bank's (pn_bankN, 0..7:
     * 0 never written 1 ours 2 unreadable); a load waiting for the audio */
    else if (!strcmp(what, "pn_cur"))
        *got = pn_cur;
    else if (!strcmp(what, "pn_next"))
        *got = pn_next;
    else if (!strcmp(what, "pn_edited"))
        *got = pn_edited();
    else if (!strcmp(what, "pn_unsaved"))
        *got = pn_unsaved();
    else if (!strcmp(what, "pn_g"))
        *got = pn_g;
    else if (!strcmp(what, "pn_rc"))
        *got = pn_last_rc;
    else if (!strcmp(what, "pn_writes"))
        *got = pn_writes;
    else if (!strncmp(what, "pn_steps", 8))
        *got = pn_steps[clamp(atoi(what + 8) - 1, 0, PN_N - 1)];
    else if (!strncmp(what, "pn_notes", 8))
        *got = pn_notes[clamp(atoi(what + 8) - 1, 0, PN_N - 1)];
    else if (!strncmp(what, "pn_st", 5))
        *got = pn_st[clamp(atoi(what + 5) - 1, 0, PN_N - 1)];
    else if (!strncmp(what, "pn_bank", 7))
        *got = pn_bank_st[clamp(atoi(what + 7), 0, PN_BANKS - 1)];
    else if (!strcmp(what, "ptn_swap"))
        *got = ptn_swap;
    /* the preset's pattern (0 none, 1..64), PATTERN RECALL (0 SOUND, 1 +PATTERN), what it did at the last load (POL_*:
     * 0 nothing 1 in 2 at the loop's end 3 kept 4 empty); SAVE AS's page (0 the preset's, 1 the pattern's) and action
     * (0 SAVE, 1 RENAME, 2 DELETE); the app's store writes to object N (app.h's numbers) */
    else if (!strcmp(what, "plink"))
        *got = pr_link;
    else if (!strcmp(what, "pfollow"))
        *got = pr_follow;
    else if (!strcmp(what, "po_link"))
        *got = po_link_st;
    else if (!strcmp(what, "ps_ctx"))
        *got = ps_ctx;
    else if (!strcmp(what, "ps_act"))
        *got = ps_act;
    else if (!strncmp(what, "obj_writes", 10))
        *got = (int)st_writes[clamp(atoi(what + 10), 0, OBJ_NOBJ - 1)];
    else if (!strcmp(what, "pr_kind"))       /* the preset in use: 0 INIT 1 FACTORY 2 USER; its number (1..); edited */
        *got = pr_kind;
    else if (!strcmp(what, "pr_num"))
        *got = pr_num + 1;
    else if (!strcmp(what, "pr_mod"))
        *got = pr_mod;
    else if (!strcmp(what, "pr_rc"))         /* the last store write's result (0 ok); writes made (banks, state) */
        *got = pr_last_rc;
    else if (!strcmp(what, "pr_writes"))
        *got = pr_writes;
    else if (!strcmp(what, "pr_sel_kind"))   /* the preset PRESET (or ALGO over its overlay) last loaded */
        *got = pp_kind;
    else if (!strcmp(what, "pr_sel_num"))
        *got = pp_num + 1;
    else if (!strncmp(what, "prm_macro", 9)) /* prm_macroN: parameter N can be a macro's target (in MACROS' list) */
        *got = PRM_T[clamp(atoi(what + 9), 0, PRM_N - 1)].name != 0;
    else if (!strncmp(what, "prm_mutate", 10))   /* prm_mutateN: MUTATE may change parameter N */
        *got = EX_MUT[clamp(atoi(what + 10), 0, PRM_N - 1)].kind != EASEL_MUT_KEEP;
    else if (!strcmp(what, "prm_n"))         /* the parameters a preset holds now */
        *got = PRM_N;
    else if (!strcmp(what, "pm_mac"))        /* MACROS: the macro edited (ALGO), its slot (K1), 1.. */
        *got = pm_mac + 1;
    else if (!strcmp(what, "pm_slot"))
        *got = pm_slot + 1;
    else if (!strcmp(what, "pr_to"))         /* SAVE AS: the slot written (1..64) */
        *got = ps_to + 1;
    else if (!strncmp(what, "pr_user", 7))   /* pr_userN: user slot N (1..64): 0 ok, 1 empty, 2 damaged */
        *got = pr_ust[clamp(atoi(what + 7) - 1, 0, USER_N - 1)];
    else if (!strncmp(what, "pr_bank", 7))   /* pr_bankN: bank N (0..4): 0 never written, 1 ours, 2 unreadable */
        *got = pr_bank_st[clamp(atoi(what + 7), 0, USER_BANKS - 1)];
    else if (!strncmp(what, "pr_name_is_", 11))   /* the name in use is this (_ for a space): 1 */
    {
        char n[EASEL_PR_NAME + 1];
        int i;
        for (i = 0; i < (int)EASEL_PR_NAME && what[11 + i]; i++)
            n[i] = what[11 + i] == '_' ? ' ' : what[11 + i];
        n[i] = 0;
        *got = !strncmp(n, pr_name, EASEL_PR_NAME);
    }
    else if (!strncmp(what, "mpos", 4))      /* mposN: macro N's position (0..3) */
        *got = mac_pos[clamp(atoi(what + 4), 0, (int)MACROS - 1)];
    else if (!strncmp(what, "mtgt", 4))      /* mtgtMS: macro M's target S: the parameter's number + 1 (0 none) */
        *got = mac_as[clamp(what[4] - '0', 0, (int)MACROS - 1)][clamp(what[5] - '0', 0, (int)MSLOTS - 1)].target;
    else if (!strncmp(what, "mdep", 4))      /* mdepMS: its depth, % */
        *got = mac_as[clamp(what[4] - '0', 0, (int)MACROS - 1)][clamp(what[5] - '0', 0, (int)MSLOTS - 1)].depth;
    else if (!strncmp(what, "pbase", 5))     /* pbaseN: parameter N's base (what the knobs set) */
        *got = prm_base[clamp(atoi(what + 5), 0, PRM_N - 1)];
    else if (!strncmp(what, "pval", 4))      /* pvalN: parameter N as the engine reads it */
        *got = *PRM_T[clamp(atoi(what + 4), 0, PRM_N - 1)].v;
    else if (!strcmp(what, "rnd_seed_low"))  /* the random generator's state, its low 16 bits (a preset's seed in) */
        *got = (int)(rnd.s & 0xFFFFu);
    else if (!strcmp(what, "hm_cells"))      /* HOME: activity cells drawn (each alone); their pixels / 100 */
        *got = (int)scr.n_hm;
    else if (!strcmp(what, "hm_px100"))
        *got = (int)(scr.hm_px / 100u);
    else if (!strcmp(what, "hm_ago"))        /* ms since a cell was last drawn */
        *got = (int)(plat_ms() - scr.hm_at);
    else if (!strcmp(what, "pf_full"))       /* PATCH: the field drawn whole; a lamp's box alone; their pixels / 100 */
        *got = (int)scr.n_pf;
    else if (!strcmp(what, "fc_audit"))      /* FACTORY COLLECTION 01: the issues found in all 32 (fc_audit) */
    {
        int32_t i, n = 0;
        for (i = 0; i < FACT_N; i++)
            n += fc_audit(i);
        *got = n;
    } else if (!strncmp(what, "fc_audit", 8))   /* fc_auditN: preset N's (1..32) */
        *got = fc_audit(atoi(what + 8) - 1);
    else if (!strcmp(what, "fc_why"))        /* the last issue: preset x 100 + kind */
        *got = fc_why;
    else if (!strcmp(what, "fc_fixtures"))   /* 1: the TEST fixtures in the factory slots */
        *got = pr_fixtures;
    else if (!strcmp(what, "fc_finite"))     /* 1: the engine's state all finite numbers (the voice, the envelope, the
                                               * cells, the matrix, random, the oscillator's pitch) */
    {
        int32_t i, ok = 1;
        float f[8] = {cur_hz, voice_level, gain_now, lpg_level, env.level, press_sm, seq_sm, tail_vel};
        for (i = 0; i < 8; i++)
            ok &= f[i] == f[i] && f[i] < 1e30f && f[i] > -1e30f;
        for (i = 0; i < (int32_t)EASEL_MX_DST_COUNT; i++)
            ok &= mx.out[i] == mx.out[i] && mx.out[i] <= 1.0f && mx.out[i] >= -1.0f;
        for (i = 0; i < (int32_t)EASEL_RND_N; i++)
            ok &= rnd.v[i] == rnd.v[i] && rnd.sm[i] == rnd.sm[i];
        *got = ok;
    } else if (!strcmp(what, "pf_anim"))       /* PATCH: the moving cords' frames drawn (rows only), since boot */
        *got = (int)scr.n_pfa;
    else if (!strcmp(what, "pf_moving"))     /* PATCH: cords moving now (a drop or a pull) */
        *got = (int)pf_moving;
    else if (!strcmp(what, "pf_lamps"))
        *got = (int)scr.n_lamp;
    else if (!strcmp(what, "pf_px100"))
        *got = (int)(scr.pf_px / 100u);
    else if (!strcmp(what, "pf_ago"))        /* ms since the field was last drawn whole */
        *got = (int)(plat_ms() - scr.pf_at);
    else if (!strncmp(what, "pf_lamp", 7) && what[7] >= '0' && what[7] <= '7' && !what[8])   /* pf_lamp0..7: as drawn */
        *got = scr.pf_lamp[what[7] - '0'];
    else if (!strcmp(what, "pf_dup"))        /* the slot picked is a duplicate (the table's rule, as shown) */
        *got = pat_is_dup(pat_src, pat_dst, pat_state, pat_sel);
    else if (!strcmp(what, "env_px"))        /* where the ENV display puts the envelope now (-1 idle) */
    {
        vis_t v;
        ev_geom_t g = ev_geom();
        vis_take(&v);
        *got = ev_play_x(&g, &v);
    }
    else if (!strcmp(what, "env_seg_s"))     /* its sustain segment's first column, and the decay's */
        *got = ev_geom().xs;
    else if (!strcmp(what, "env_seg_d"))
        *got = ev_geom().xd;
    else if (!strcmp(what, "vis_stage"))     /* the snapshot: the envelope's stage, cells and peaks x 1000 */
    {
        vis_t v;
        vis_take(&v);
        *got = v.stage;
    }
    else if (!strncmp(what, "vis_", 4))
    {
        vis_t v;
        float f;
        vis_take(&v);
        f = !strcmp(what, "vis_cell1") ? v.cell1 : !strcmp(what, "vis_cell2") ? v.cell2 : !strcmp(what, "vis_pk1") ? v.pk1
          : !strcmp(what, "vis_pk2") ? v.pk2 : !strcmp(what, "vis_env") ? v.env : -1.0f;
        *got = (int)(f * 1000.0f + 0.5f);
    }
    else if (!strcmp(what, "ph_fill"))       /* PULSER: the ring's points since its time scale, and the scale */
        *got = (int)ph_fill;
    else if (!strcmp(what, "cap_on"))        /* VIS_*: what the interrupt captures for the screen shown */
        *got = vis_on;
    else if (!strcmp(what, "cap_work"))      /* blocks with snapshot work / ring work since the screen changed */
        *got = (int)vis_work;
    else if (!strcmp(what, "ring_work"))
        *got = (int)ph_work;
    else if (!strncmp(what, "sq_", 3) || !strncmp(what, "rv_", 3))   /* the snapshot: SEQUENCER (sq_stage 1..5, sq_started,
                                              * sq_adv_age, sq_pls_age blocks), SPRING REVERB (rv_dry, rv_wet x 1000, rv_active) */
    {
        vis_t v;
        vis_take(&v);
        if (!strcmp(what, "sq_stage")) *got = v.sstage + 1;
        else if (!strcmp(what, "sq_started")) *got = v.sstarted;
        else if (!strcmp(what, "sq_adv_age")) *got = (int)v.s_adv_age;
        else if (!strcmp(what, "sq_pls_age")) *got = (int)v.s_pls_age;
        else if (!strcmp(what, "rv_dry")) *got = (int)(v.rdry * 1000.0f + 0.5f);
        else if (!strcmp(what, "rv_wet")) *got = (int)(v.rwet * 1000.0f + 0.5f);
        else if (!strcmp(what, "rv_active")) *got = v.ractive;
        else if (!strcmp(what, "rv_rt_hi_ms")) *got = (int)(rvb_rt_hi((float)rvb_ms() * 0.001f, (float)rvb_damp * 0.01f) * 1000.0f + 0.5f);
        else return 0;
    }
    else if (!strcmp(what, "ph_dec"))
        *got = (int)ph_dec;
    else if (!strncmp(what, "pu_", 3) || !strncmp(what, "sou_", 4))   /* the snapshot: PULSER (pu_count, pu_active,
                                              * pu_age blocks), UNCERTAINTY (sou_count, sou_age, sou_vN, sou_smN x 1000) */
    {
        vis_t v;
        int k = what[strlen(what) - 1] - '0';
        vis_take(&v);
        k = k < 0 || k > 3 ? 0 : k;
        if (!strcmp(what, "pu_count")) *got = (int)v.pcount;
        else if (!strcmp(what, "pu_active")) *got = v.pactive;
        else if (!strcmp(what, "pu_age")) *got = (int)v.p_age;
        else if (!strcmp(what, "sou_count")) *got = (int)v.rcount;
        else if (!strcmp(what, "sou_age")) *got = (int)v.r_age;
        else if (!strncmp(what, "sou_sm", 6)) *got = (int)(v.rsm[k] * 1000.0f + 0.5f);
        else if (!strncmp(what, "sou_v", 5)) *got = (int)(v.rv[k] * 1000.0f + 0.5f);
        else return 0;
    }
    else if (!strcmp(what, "ui_sld"))
        *got = (int)scr.n_sld;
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
