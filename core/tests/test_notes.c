/* SPDX-License-Identifier: MPL-2.0 */
/* Host test of core/easel_notes and core/easel_pitch. cc -std=c99 -Wall -Wextra -pedantic (libm only as reference) */
#include <math.h>
#include <stdio.h>
#include "../easel_notes.h"
#include "../easel_pitch.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static int top(const easel_notes_t *s) { uint8_t n, v; return easel_notes_top(s, &n, &v) ? (int)n : -1; }
int main(void)
{
    easel_notes_t s; uint8_t n, v; int i;
    easel_notes_init(&s);
    CHECK(top(&s) == -1);
    easel_notes_on(&s, EASEL_SRC_KEYS, 60, 100);                      /* one note */
    CHECK(top(&s) == 60); CHECK(easel_notes_top(&s, &n, &v) && v == 100);
    easel_notes_off(&s, EASEL_SRC_KEYS, 60);                          /* released */
    CHECK(top(&s) == -1);
    easel_notes_on(&s, EASEL_SRC_KEYS, 60, 90);                       /* change from one note to another */
    easel_notes_off(&s, EASEL_SRC_KEYS, 60); easel_notes_on(&s, EASEL_SRC_KEYS, 64, 80);
    CHECK(top(&s) == 64);
    easel_notes_on(&s, EASEL_SRC_KEYS, 67, 70);                       /* 64 held, 67 on top */
    CHECK(top(&s) == 67 && s.n == 2);
    easel_notes_off(&s, EASEL_SRC_KEYS, 67);                          /* last released: 64 comes back, with its velocity */
    CHECK(easel_notes_top(&s, &n, &v) && n == 64 && v == 80);
    easel_notes_on(&s, EASEL_SRC_KEYS, 60, 50); easel_notes_on(&s, EASEL_SRC_KEYS, 72, 60);
    easel_notes_off(&s, EASEL_SRC_KEYS, 60);                          /* an older one released: top unchanged */
    CHECK(top(&s) == 72 && s.n == 2);
    easel_notes_off(&s, EASEL_SRC_KEYS, 72); CHECK(top(&s) == 64);
    easel_notes_off(&s, EASEL_SRC_KEYS, 64); CHECK(top(&s) == -1 && s.n == 0);
    easel_notes_off(&s, EASEL_SRC_KEYS, 99); CHECK(s.n == 0);         /* off of a note not held: nothing */
    /* sources are independent */
    easel_notes_on(&s, EASEL_SRC_KEYS, 60, 100); easel_notes_on(&s, EASEL_SRC_MIDI, 60, 100);
    CHECK(s.n == 2);
    easel_notes_off(&s, EASEL_SRC_MIDI, 60); CHECK(top(&s) == 60 && s.n == 1);
    easel_notes_off(&s, EASEL_SRC_KEYS, 60); CHECK(s.n == 0);
    /* pressed again while held: moves to the top, no duplicate */
    easel_notes_on(&s, EASEL_SRC_KEYS, 60, 1); easel_notes_on(&s, EASEL_SRC_KEYS, 62, 1); easel_notes_on(&s, EASEL_SRC_KEYS, 60, 2);
    CHECK(s.n == 2 && top(&s) == 60);
    easel_notes_off(&s, EASEL_SRC_KEYS, 60); CHECK(top(&s) == 62);
    easel_notes_init(&s);
    /* full: the oldest is dropped, never an overflow */
    for (i = 0; i < 40; i++) easel_notes_on(&s, EASEL_SRC_MIDI, (uint8_t)i, 100);
    CHECK(s.n == EASEL_NOTES_MAX && top(&s) == 39);
    for (i = 0; i < 8; i++) easel_notes_off(&s, EASEL_SRC_MIDI, (uint8_t)i);       /* 0..7 were dropped: nothing to free */
    CHECK(s.n == EASEL_NOTES_MAX);
    easel_notes_off(&s, EASEL_SRC_MIDI, 8); CHECK(s.n == EASEL_NOTES_MAX - 1u);    /* 8 was the oldest kept */
    /* pitch: A4 = 440, octaves exact, every note within 1e-6 relative of libm */
    CHECK(fabsf(easel_midi_to_hz(69) - 440.0f) < 1e-3f);
    CHECK(fabsf(easel_midi_to_hz(81) - 880.0f) < 2e-3f);
    CHECK(fabsf(easel_midi_to_hz(57) - 220.0f) < 1e-3f);
    CHECK(fabsf(easel_midi_to_hz(60) - 261.6256f) < 1e-3f);
    { double worst = 0; int k;
      for (k = 0; k < 128; k++) { double r = (double)easel_midi_to_hz(k), e = 440.0 * pow(2.0, (k - 69) / 12.0), d = fabs(r / e - 1.0); if (d > worst) worst = d; }
      printf("midi_to_hz worst relative error vs libm: %.3g\n", worst); CHECK(worst < 1e-6); }
    CHECK(easel_midi_to_hz(-5) == easel_midi_to_hz(0)); CHECK(easel_midi_to_hz(500) == easel_midi_to_hz(127));
    puts(fails ? "NOTES/PITCH TEST FAILED" : "notes+pitch test ok");
    return fails != 0;
}
