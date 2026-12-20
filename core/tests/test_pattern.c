/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: the pattern sequencer (core/easel_pattern). The player against a reference walked block by block; a
 * LIVE take played back on the very blocks it was played (any tempo 40..240 BPM, any division: no quantisation), notes
 * shorter than a block kept, legato, the loop's wrap; the recorder's ends (the nearest step, notes past it dropped or
 * cut, 64 notes, 64 steps, nothing played); STEP entry and undo; the MIDI clock's ticks exact in the position; the
 * record packed and read back, damage refused. */
#include <string.h>
#include "test_util.h"
#include "../easel_pattern.h"

static const uint32_t DIV24[6] = {24, 12, 8, 6, 4, 3};   /* the app's divisions, MIDI ticks a step */

static uint32_t adv_for(uint32_t bpm, uint32_t div24)    /* the position's advance in a 256-sample block at 44.1 kHz */
{
    double a = (double)bpm / 60.0 * 24.0 / (double)div24 * (double)EASEL_PAT_POS_STEP * 256.0 / 44100.0;
    return (uint32_t)(a + 0.5);
}

static void t_units(void)
{
    uint32_t i;
    for (i = 0; i < 6; i++)
        TU_CHECK(EASEL_PAT_POS_STEP % DIV24[i] == 0, "a MIDI tick is a whole number of units (%u ticks a step)",
                 (unsigned)DIV24[i]);
    TU_CHECK(EASEL_PAT_POS_STEP % EASEL_PAT_SUB == 0, "a sub-tick is whole");
    TU_CHECK((uint64_t)EASEL_PAT_STEPS * EASEL_PAT_POS_STEP < 4294967296ull, "64 steps fit 32 bits");
    TU_CHECK(EASEL_PAT_STEPS * EASEL_PAT_SUB <= 65536u, "a note's time fits 16 bits");
    for (i = 0; i < 6; i++) {                /* a sub-tick is never longer than a block: 40 BPM, each division */
        uint32_t a = adv_for(40, DIV24[i]);
        TU_CHECK(a >= EASEL_PAT_POS_SUB, "40 BPM %u: a block %u >= a sub-tick %u", (unsigned)DIV24[i], (unsigned)a,
                 (unsigned)EASEL_PAT_POS_SUB);
    }
}

/* the reference: what sounds from the start of block b (position P), the notes walked by hand */
typedef struct { int note; int on; } ref_t;

static void t_player_basic(void)
{
    easel_pattern_t p;
    easel_pat_player_t pl;
    easel_pat_out_t o;
    uint32_t S = EASEL_PAT_POS_SUB, k;
    easel_pat_clear(&p, 4);
    p.n = 3;                                 /* 60 at 0 for a step; 62 at 1.5 steps, 100 sub-ticks; 64 at 3 steps, to
                                              * the end */
    p.ev[0].t = 0;     p.ev[0].len = 512; p.ev[0].note = 60; p.ev[0].vel = 100;
    p.ev[1].t = 768;   p.ev[1].len = 100; p.ev[1].note = 62; p.ev[1].vel = 50;
    p.ev[2].t = 1536;  p.ev[2].len = 512; p.ev[2].note = 64; p.ev[2].vel = 127;
    TU_CHECK(easel_pat_valid(&p), "valid");
    easel_pat_play_start(&pl, 0);
    easel_pat_play_run(&pl, &p, 0, &o);      /* the first block: the note at 0 at once */
    TU_CHECK(o.on && o.note == 60 && o.vel == 100, "starts at once: %d %d", o.note, o.on);
    easel_pat_play_run(&pl, &p, 511 * S, &o);
    TU_CHECK(!o.on && o.note == 60, "held");
    easel_pat_play_run(&pl, &p, 1 * S, &o);  /* at its end exactly: off */
    TU_CHECK(o.note == -1, "ends at its end: %d", o.note);
    easel_pat_play_run(&pl, &p, 255 * S, &o);
    TU_CHECK(o.note == -1, "a silence");
    easel_pat_play_run(&pl, &p, 1 * S, &o);  /* 768: begins at exactly the block's start */
    TU_CHECK(o.on && o.note == 62 && o.vel == 50, "62 at 768");
    easel_pat_play_run(&pl, &p, 300 * S, &o);   /* past its end (100) in one run: it began the run before: off now */
    TU_CHECK(o.note == -1 && !o.on, "62 over");
    easel_pat_play_run(&pl, &p, 1080 * S, &o);  /* 1068 .. across 1536 and the loop's end (2048) to 100: 64 begun, ended
                                                 * at the loop's end; the loop again: 60 at 0 */
    TU_CHECK(o.on && o.note == 60 && pl.loops == 1, "wrapped: %d loops %u", o.note, (unsigned)pl.loops);
    (void)k;
}

/* LENGTH: a note exactly at the loop's end, or past it, never begins; one across it ends there; shortened then set back:
 * the same notes, played as before */
static void t_length(void)
{
    easel_pattern_t p;
    easel_pat_player_t pl;
    easel_pat_out_t o;
    uint32_t S = EASEL_PAT_POS_SUB, k, ons = 0;
    easel_pat_clear(&p, 8);
    p.n = 3;
    p.ev[0].t = 0;    p.ev[0].len = 100; p.ev[0].note = 60; p.ev[0].vel = 100;
    p.ev[1].t = 1800; p.ev[1].len = 600; p.ev[1].note = 62; p.ev[1].vel = 100;   /* across step 4 (2048) */
    p.ev[2].t = 2048; p.ev[2].len = 100; p.ev[2].note = 64; p.ev[2].vel = 100;   /* exactly at step 4 */
    p.steps = 4;                             /* LENGTH 4: the loop's end at 2048 */
    easel_pat_play_start(&pl, 0);
    for (k = 0; k < 2000; k++) {             /* blocks of 7 sub-ticks: the end crossed many ways */
        easel_pat_play_run(&pl, &p, k ? 7 * S : 0, &o);
        TU_CHECK(o.note != 64, "the note at the loop's end never plays");
        ons += o.on;
        if (o.note == 62)
            TU_CHECK((pl.pos == 0 && pl.fresh) || pl.pos / S < 2048, "62 ends at the loop's end");
    }
    TU_CHECK(ons >= 2 * 6, "the two others each loop: %u", (unsigned)ons);
    for (k = 0; k < 8 * 512; k += 512) {     /* a loop wrapping exactly on blocks: the same */
        easel_pat_play_start(&pl, 0);
        easel_pat_play_run(&pl, &p, 0, &o);
        easel_pat_play_run(&pl, &p, 2048 * S, &o);
        TU_CHECK(o.note == 60 && pl.loops == 1, "exactly at the end: the start, not 64");
    }
    p.steps = 8;                             /* longer again: all three, as they were */
    TU_CHECK(p.n == 3 && p.ev[2].t == 2048 && p.ev[1].len == 600, "kept");
    easel_pat_play_start(&pl, 0);
    easel_pat_play_run(&pl, &p, 0, &o);
    easel_pat_play_run(&pl, &p, 2048 * S, &o);
    TU_CHECK(o.on && o.note == 64, "longer: 64 plays at 2048");
}

static void t_cue(void)
{
    easel_pattern_t p;
    easel_pat_player_t pl;
    easel_pat_out_t o;
    uint32_t tu = easel_pat_tick_units(6);   /* a MIDI tick at 1/16 */
    easel_pat_clear(&p, 2);
    p.n = 2;                                 /* notes at 0 and in the last tick of the loop (which a cue must not play) */
    p.ev[0].t = 0;   p.ev[0].len = 100; p.ev[0].note = 60; p.ev[0].vel = 100;
    p.ev[1].t = 1000; p.ev[1].len = 24; p.ev[1].note = 61; p.ev[1].vel = 100;
    easel_pat_play_cue(&pl, &p, tu);
    TU_CHECK(easel_pat_play_cued(&pl), "cued");
    easel_pat_play_run(&pl, &p, 0, &o);
    TU_CHECK(o.note == -1, "silent at the cue");
    easel_pat_play_run(&pl, &p, tu - 1, &o);
    TU_CHECK(o.note == -1 && easel_pat_play_cued(&pl), "silent until the tick (the last tick's note not played)");
    easel_pat_play_run(&pl, &p, 1, &o);      /* the tick: the loop's start */
    TU_CHECK(o.on && o.note == 60 && pl.loops == 0 && !easel_pat_play_cued(&pl), "the start on the tick: %d", o.note);
    easel_pat_play_run(&pl, &p, 2 * EASEL_PAT_POS_STEP - 1, &o);
    TU_CHECK(o.on && o.note == 61 && pl.loops == 0, "then the loop as ever");
    easel_pat_play_run(&pl, &p, 1, &o);
    TU_CHECK(o.note == 60 && pl.loops == 1, "and round");
    easel_pat_play_cue(&pl, &p, 0);
    easel_pat_play_run(&pl, &p, 0, &o);
    TU_CHECK(o.on && o.note == 60, "a cue of 0: at once");
}

static void t_short_and_legato(void)
{
    easel_pattern_t p;
    easel_pat_player_t pl;
    easel_pat_out_t o;
    uint32_t S = EASEL_PAT_POS_SUB, blk = 40 * S;
    easel_pat_clear(&p, 1);
    p.n = 3;                                 /* a note of 3 sub-ticks inside one block; two notes legato */
    p.ev[0].t = 50;  p.ev[0].len = 3;   p.ev[0].note = 70; p.ev[0].vel = 90;
    p.ev[1].t = 200; p.ev[1].len = 100; p.ev[1].note = 71; p.ev[1].vel = 91;
    p.ev[2].t = 300; p.ev[2].len = 100; p.ev[2].note = 72; p.ev[2].vel = 92;
    TU_CHECK(easel_pat_valid(&p), "valid");
    easel_pat_play_start(&pl, 0);
    easel_pat_play_run(&pl, &p, 0, &o);
    easel_pat_play_run(&pl, &p, blk, &o);    /* 0..40 */
    TU_CHECK(o.note == -1, "nothing yet");
    easel_pat_play_run(&pl, &p, blk, &o);    /* ..80: 70 began at 50 and ended at 53, within: it sounds a block */
    TU_CHECK(o.on && o.note == 70, "a short note kept a block: %d", o.note);
    easel_pat_play_run(&pl, &p, blk, &o);    /* ..120: then off */
    TU_CHECK(o.note == -1, "then off");
    easel_pat_play_run(&pl, &p, 100 * S, &o);   /* ..220: 71 */
    easel_pat_play_run(&pl, &p, 80 * S, &o);    /* ..300: 72 at exactly 300, 71 ended there: one strike, legato */
    TU_CHECK(o.on && o.note == 72 && o.vel == 92, "legato: %d", o.note);
}

/* a performance played into the recorder at block starts, then the take played: the same note at every block */
static void t_roundtrip(void)
{
    uint32_t ti, di, trial, notes_total = 0;
    static const uint32_t BPM[4] = {40, 90, 120, 240};
    for (ti = 0; ti < 4; ti++)
        for (di = 0; di < 6; di++)
            for (trial = 0; trial < 6; trial++) {
                easel_pattern_t take;
                easel_pat_rec_t r;
                easel_pat_player_t pl;
                easel_pat_out_t o;
                uint32_t adv = adv_for(BPM[ti], DIV24[di]), b, nb, at = 12345u, first = 0, end_b, bad = 0, strikes_ok = 1;
                int played[3000], note = -1, have = 0;
                uint8_t onset[3000];
                nb = 5u + (uint32_t)((uint64_t)EASEL_PAT_POS_STEP * 8u / adv);   /* from the first note (block 5),
                                              * just under 8 steps of playing: the take ends there */
                easel_pat_rec_begin(&r, &take);
                for (b = 0; b < nb; b++) {   /* at each block's start the hands may change the note (about 40 notes in
                                              * the 8 steps kept, whatever the blocks a step: fewer than 64) */
                    uint32_t x = (uint32_t)((uint64_t)(tu_rand() % 1000000u) * (nb / 8u + 1u) / 1000000u);
                    onset[b] = 0;
                    if (b == 5u || (have && x < 4u)) {      /* a new note (sometimes the same one again) */
                        note = 48 + (int)(tu_rand() % 24u);
                        easel_pat_rec_note(&r, at, note, 1u + tu_rand() % 127u);
                        if (!have)
                            first = b;
                        have = 1;
                        onset[b] = 1;
                    } else if (have && note >= 0 && x < 6u) {    /* let go: a silence */
                        note = -1;
                        easel_pat_rec_note(&r, at, -1, 0);
                    }
                    played[b] = note;
                    at += adv;
                }
                end_b = nb;                  /* (the first note at block 5: just under 8 steps from it: the loop 8) */
                easel_pat_rec_end(&r, 12345u + end_b * adv);
                TU_CHECK(easel_pat_valid(&take) && take.n >= 12u && take.n < 64u && take.steps == 8u,
                         "a valid take, of many notes: %u notes, %u steps", take.n, take.steps);
                notes_total += take.n;
                easel_pat_play_start(&pl, 0);
                for (b = first; b < end_b; b++) {   /* the take from its first block: the same blocks */
                    easel_pat_play_run(&pl, &take, b == first ? 0u : adv, &o);
                    if (o.note != played[b] && b + 1u < end_b)
                        bad++;
                    if (onset[b] && !o.on)
                        strikes_ok = 0;
                }
                TU_CHECK(!bad && strikes_ok, "%u BPM, %u ticks a step: %u blocks differ, strikes %d", (unsigned)BPM[ti],
                         (unsigned)DIV24[di], (unsigned)bad, strikes_ok);
            }
    printf("round trip: 144 takes, %u notes, each on the block it was played\n", (unsigned)notes_total);
}

static void t_recorder_ends(void)
{
    easel_pattern_t take;
    easel_pat_rec_t r;
    uint32_t P = EASEL_PAT_POS_STEP, S = EASEL_PAT_POS_SUB, i;
    /* nothing played */
    easel_pat_rec_begin(&r, &take);
    TU_CHECK(easel_pat_rec_end(&r, 5 * P) == 0 && take.n == 0, "no note: no pattern");
    /* the end at 15.6 steps: 16; durations and velocity kept to the sub-tick */
    easel_pat_rec_begin(&r, &take);
    easel_pat_rec_note(&r, 1000 * P, 60, 100);                 /* the loop starts here */
    easel_pat_rec_note(&r, 1000 * P + 300 * S, -1, 0);         /* held 300 sub-ticks */
    easel_pat_rec_note(&r, 1000 * P + 1000 * S + 7, 64, 33);   /* (7 units past a sub-tick: truncated) */
    easel_pat_rec_note(&r, 1000 * P + 1777 * S, 65, 127);      /* legato */
    TU_CHECK(easel_pat_rec_end(&r, 1000 * P + 15 * P + 6 * P / 10) == 1, "a take");
    TU_CHECK(take.steps == 16 && take.n == 3, "16 steps, 3 notes: %u %u", take.steps, take.n);
    TU_CHECK(take.ev[0].t == 0 && take.ev[0].len == 300 && take.ev[0].vel == 100, "the first: %u %u", take.ev[0].t,
             take.ev[0].len);
    TU_CHECK(take.ev[1].t == 1000 && take.ev[1].len == 777 && take.ev[1].vel == 33, "the second");
    TU_CHECK(take.ev[2].t == 1777 && (uint32_t)take.ev[2].t + take.ev[2].len == (uint32_t)(15 * 512 + 512 * 6 / 10) &&
                 take.ev[2].note == 65, "the third held to the end: %u", take.ev[2].len);
    /* the end at 16.4 steps with a note begun at 16.1 still held: 17 (nearest 16, but the note whole), nothing dropped,
     * nothing cut; the end at 16.4 with the last note over at 15.5: 16 */
    easel_pat_rec_begin(&r, &take);
    easel_pat_rec_note(&r, 0, 60, 100);
    easel_pat_rec_note(&r, 15 * P, 61, 100);
    easel_pat_rec_note(&r, 16 * P + P / 10, 62, 100);
    easel_pat_rec_end(&r, 16 * P + 4 * P / 10);
    TU_CHECK(take.steps == 17 && take.n == 3 && take.ev[1].t + take.ev[1].len == 16 * 512 + 51 &&
                 take.ev[2].t + take.ev[2].len == 16 * 512 + 204, "16.4, held: %u steps %u notes", take.steps, take.n);
    easel_pat_rec_begin(&r, &take);
    easel_pat_rec_note(&r, 0, 60, 100);
    easel_pat_rec_note(&r, 15 * P, 61, 100);
    easel_pat_rec_note(&r, 15 * P + P / 2, -1, 0);
    easel_pat_rec_end(&r, 16 * P + 4 * P / 10);
    TU_CHECK(take.steps == 16 && take.n == 2 && take.ev[1].len == 256, "16.4, let go: %u steps", take.steps);
    /* the end at 15.6 with a note held from 15.2: 16 (the nearest, the note whole to 15.6) */
    easel_pat_rec_begin(&r, &take);
    easel_pat_rec_note(&r, 0, 60, 100);
    easel_pat_rec_note(&r, 15 * P + P / 5, 61, 100);
    easel_pat_rec_end(&r, 15 * P + 3 * P / 5);
    TU_CHECK(take.steps == 16 && take.ev[1].len == 205, "15.6: %u %u", take.steps, take.ev[1].len);
    /* 64 notes: the 65th refused, the take full */
    easel_pat_rec_begin(&r, &take);
    for (i = 0; i < 64; i++)
        TU_CHECK(easel_pat_rec_note(&r, i * P / 2, 60 + (int)(i % 12), 90) == 0, "note %u", (unsigned)i);
    TU_CHECK(easel_pat_rec_note(&r, 64 * P / 2, 72, 90) == 1 && r.full && take.n == 64, "the 65th: full");
    easel_pat_rec_end(&r, 33 * P);
    TU_CHECK(take.n == 64 && take.steps == 33 && easel_pat_valid(&take), "64 notes kept");
    /* 64 steps */
    easel_pat_rec_begin(&r, &take);
    easel_pat_rec_note(&r, 7, 60, 90);
    TU_CHECK(!easel_pat_rec_full(&r, 7 + 64 * P - 1) && easel_pat_rec_full(&r, 7 + 64 * P), "full at 64 steps");
    easel_pat_rec_end(&r, 7 + 70 * P);
    TU_CHECK(take.steps == 64 && take.ev[0].len == 64 * 512, "64 steps, the note cut: %u %u", take.steps,
             take.ev[0].len);
    /* the same sub-tick twice: the later note in place of the first; a press and release in a sub-tick then a note */
    easel_pat_rec_begin(&r, &take);
    easel_pat_rec_note(&r, 0, 60, 90);
    easel_pat_rec_note(&r, 10, 62, 91);
    easel_pat_rec_note(&r, 100 * S, 63, 92);
    easel_pat_rec_note(&r, 100 * S + 5, -1, 0);
    easel_pat_rec_note(&r, 100 * S + 9, 64, 93);
    easel_pat_rec_end(&r, P);
    TU_CHECK(take.n == 2 && take.ev[0].note == 62 && take.ev[1].note == 64 && easel_pat_valid(&take),
             "one sub-tick: the later: %u %u", take.n, take.ev[0].note);
    TU_CHECK(easel_pat_rec_elapsed(&r, 5 * P) == 5 * P, "elapsed");
}

static void t_step(void)
{
    easel_pattern_t p;
    easel_pat_clear(&p, 16);
    TU_CHECK(easel_pat_step_add(&p, 0, 60, 100) == 0 && easel_pat_step_add(&p, 2, 62, 0) == 0, "two steps");
    TU_CHECK(p.ev[1].t == 1024 && p.ev[1].len == 384 && p.ev[1].vel == 1, "on step 3, 3/4, velocity at least 1");
    TU_CHECK(easel_pat_step_add(&p, 2, 63, 9) == 1 && easel_pat_step_add(&p, 64, 63, 9) == 1, "no going back, 64 steps");
    easel_pat_step_undo(&p, 1);
    TU_CHECK(p.n == 2, "undo of a rest: nothing");
    easel_pat_step_undo(&p, 2);
    TU_CHECK(p.n == 1 && easel_pat_valid(&p), "undo");
}

static void t_record(void)
{
    easel_pattern_t p, q;
    easel_pat_cfg_t c = {1, 3, 120}, d;
    uint8_t b[EASEL_PAT_REC_MAX];
    uint32_t n, i;
    easel_pat_clear(&p, 12);
    for (i = 0; i < 64; i++) {
        p.ev[i].t = (uint16_t)(i * 300);
        p.ev[i].len = (uint16_t)(1 + i * 4);
        p.ev[i].note = (uint8_t)(i * 2);
        p.ev[i].vel = (uint8_t)(1 + i);
    }
    p.n = 64;
    TU_CHECK(easel_pat_valid(&p), "valid");
    n = easel_pat_pack(&p, &c, b);
    TU_CHECK(n == EASEL_PAT_REC_MAX, "64 notes: %u bytes", (unsigned)n);
    memset(&q, 0, sizeof q);
    TU_CHECK(easel_pat_unpack(&q, &d, b, n) == 1 && q.n == 64 && q.steps == 12 && d.mode == 1 && d.div == 3 &&
                 d.tempo == 120 && !memcmp(q.ev, p.ev, sizeof p.ev), "read back");
    TU_CHECK(easel_pat_unpack(&q, &d, b, n - 1) == 0, "short");
    b[4] = 2;
    TU_CHECK(easel_pat_unpack(&q, &d, b, n) == 0, "another version");
    b[4] = 1;
    b[10 + 6 * 5] = 0xFF;                    /* note 5's time past note 6: out of order */
    b[10 + 6 * 5 + 1] = 0x7F;
    TU_CHECK(easel_pat_unpack(&q, &d, b, n) == 0 && q.n == 0 && q.steps == 16, "out of order: refused, cleared");
    easel_pat_clear(&p, 0);
    TU_CHECK(p.steps == 1 && p.n == 0, "clear clamps");
    n = easel_pat_pack(&p, &c, b);
    TU_CHECK(n == EASEL_PAT_REC_HEAD && easel_pat_unpack(&q, &d, b, n) == 1 && q.n == 0, "empty");
}

int main(void)
{
    t_units();
    t_player_basic();
    t_short_and_legato();
    t_cue();
    t_length();
    t_roundtrip();
    t_recorder_ends();
    t_step();
    t_record();
    printf(tu_fail ? "test_pattern: FAILED\n" : "test_pattern: all ok\n");
    return tu_fail;
}
