/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: held-note stack for one monophonic voice, last-note priority. Pure C99, fixed size, no allocation.
 * An entry is (source, note): the same note held from the keyboard and from MIDI is two entries, so one source's
 * release never frees the other's. The top of the stack sounds; releasing it brings back the one below. */
#ifndef EASEL_NOTES_H
#define EASEL_NOTES_H
#include <stdint.h>

#define EASEL_NOTES_MAX 32u              /* entries; past that the oldest is dropped */
enum { EASEL_SRC_KEYS = 0, EASEL_SRC_MIDI = 1 };

typedef struct {
    uint32_t seq[EASEL_NOTES_MAX];       /* press order of each slot (wrap-safe differences) */
    uint8_t note[EASEL_NOTES_MAX], vel[EASEL_NOTES_MAX], src[EASEL_NOTES_MAX], used[EASEL_NOTES_MAX];
    uint32_t next;                       /* the next press's order */
    uint8_t n;                           /* slots in use */
} easel_notes_t;

void easel_notes_init(easel_notes_t *s);
void easel_notes_on(easel_notes_t *s, uint8_t src, uint8_t note, uint8_t vel);   /* a press: now the top (note 0..127) */
void easel_notes_off(easel_notes_t *s, uint8_t src, uint8_t note);               /* a release: that entry leaves */
int  easel_notes_top(const easel_notes_t *s, uint8_t *note, uint8_t *vel);       /* 1 and the sounding note, or 0 */
#endif
