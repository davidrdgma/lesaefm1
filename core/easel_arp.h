/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: a simple arpeggiator over the held notes. Pure C99, no libm, no malloc, fixed size.
 *
 * The caller hands it the notes held now (any order, repeats allowed: one note held from the keys and from MIDI is
 * one note) and asks for the next note at each step (the app: each firing of the pulser, internal or MIDI clock).
 * Modes:
 *   UP      lowest to highest, again from the lowest;
 *   DOWN    highest to lowest, again from the highest;
 *   UPDOWN  up then down, the ends played once (C E G E C E G ...);
 *   RANDOM  any held note, from its own xorshift32 (a seed: the same sequence every time).
 * The place in the pattern is the last note played, not an index: notes added or let go between steps do not jump
 * the pattern (UP plays the next held note above the last one; DOWN the next below). A new run (easel_arp_reset,
 * or the first step after an empty set) starts at the lowest (UP, UPDOWN) or the highest (DOWN). No held note: no
 * step (-1). */
#ifndef EASEL_ARP_H
#define EASEL_ARP_H
#include <stdint.h>

#define EASEL_ARP_MAX 32u

typedef enum { EASEL_ARP_OFF = 0, EASEL_ARP_UP, EASEL_ARP_DOWN, EASEL_ARP_UPDOWN, EASEL_ARP_RANDOM,
               EASEL_ARP_MODES } easel_arp_mode_t;

typedef struct {                         /* fields private: the tests read them */
    uint8_t  held[EASEL_ARP_MAX];        /* the held notes, sorted, each once */
    uint8_t  n;
    int16_t  last;                       /* the note played last (-1: a new run) */
    int8_t   dir;                        /* UPDOWN: +1 up, -1 down */
    uint32_t rng;
} easel_arp_t;

void easel_arp_init(easel_arp_t *a, uint32_t seed);
void easel_arp_set_notes(easel_arp_t *a, const uint8_t *notes, uint32_t n);   /* the held notes now (n may be 0) */
void easel_arp_reset(easel_arp_t *a);                                         /* the next step starts a new run */
int  easel_arp_step(easel_arp_t *a, easel_arp_mode_t mode);                   /* the next note, or -1 (none / OFF) */
#endif
