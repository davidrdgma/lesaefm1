/* SPDX-License-Identifier: MPL-2.0 */
#include "easel_notes.h"

/* Slots with a press order, not a shifted array: no copying, so no memmove for a compiler to emit. */
void easel_notes_init(easel_notes_t *s)
{
    uint32_t i;
    for (i = 0; i < EASEL_NOTES_MAX; i++)
        s->used[i] = 0;
    s->next = 0;
    s->n = 0;
}

void easel_notes_off(easel_notes_t *s, uint8_t src, uint8_t note)
{
    uint32_t i;
    for (i = 0; i < EASEL_NOTES_MAX; i++)
        if (s->used[i] && s->note[i] == note && s->src[i] == src) {
            s->used[i] = 0;
            s->n--;
            return;
        }
}

void easel_notes_on(easel_notes_t *s, uint8_t src, uint8_t note, uint8_t vel)
{
    uint32_t i, slot = EASEL_NOTES_MAX, oldest = 0;
    easel_notes_off(s, src, note);       /* pressed again while held: it moves to the top */
    for (i = 0; i < EASEL_NOTES_MAX; i++) {
        if (!s->used[i]) {
            slot = i;
            break;
        }
        if ((int32_t)(s->seq[i] - s->seq[oldest]) < 0)
            oldest = i;
    }
    if (slot == EASEL_NOTES_MAX) {       /* full: the oldest goes */
        slot = oldest;
        s->n--;
    }
    s->note[slot] = note;
    s->vel[slot] = vel;
    s->src[slot] = src;
    s->seq[slot] = s->next++;
    s->used[slot] = 1;
    s->n++;
}

int easel_notes_top(const easel_notes_t *s, uint8_t *note, uint8_t *vel)
{
    uint32_t i, best = EASEL_NOTES_MAX;
    for (i = 0; i < EASEL_NOTES_MAX; i++)
        if (s->used[i] && (best == EASEL_NOTES_MAX || (int32_t)(s->seq[i] - s->seq[best]) > 0))
            best = i;
    if (best == EASEL_NOTES_MAX)
        return 0;
    *note = s->note[best];
    *vel = s->vel[best];
    return 1;
}
