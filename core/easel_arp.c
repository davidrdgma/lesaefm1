/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: arpeggiator. See easel_arp.h. */
#include "easel_arp.h"

void easel_arp_init(easel_arp_t *a, uint32_t seed)
{
    a->n = 0u;
    a->last = -1;
    a->dir = 1;
    a->rng = seed ? seed : 0x2081A5EDu;
}

void easel_arp_set_notes(easel_arp_t *a, const uint8_t *notes, uint32_t n)
{
    uint32_t i, w, b0 = 0u, b1 = 0u, b2 = 0u, b3 = 0u;   /* the 128 notes as bits (no shifted array: no memmove) */
    for (i = 0; i < n; i++) {
        uint32_t v = notes[i] & 0x7Fu, bit = 1u << (v & 31u);
        if (v < 32u) b0 |= bit;
        else if (v < 64u) b1 |= bit;
        else if (v < 96u) b2 |= bit;
        else b3 |= bit;
    }
    a->n = 0u;
    for (w = 0; w < 4u; w++) {           /* read back in order: sorted, each note once, the lowest 32 kept */
        uint32_t bits = w == 0u ? b0 : (w == 1u ? b1 : (w == 2u ? b2 : b3));
        for (i = 0; i < 32u && bits; i++, bits >>= 1)
            if ((bits & 1u) && a->n < EASEL_ARP_MAX)
                a->held[a->n++] = (uint8_t)(w * 32u + i);
    }
    if (!a->n)
        easel_arp_reset(a);              /* nothing held: the next notes start a new run */
}

void easel_arp_reset(easel_arp_t *a)
{
    a->last = -1;
    a->dir = 1;
}

static int arp_above(const easel_arp_t *a, int last)   /* the first held note above last, or -1 */
{
    uint32_t i;
    for (i = 0; i < a->n; i++)
        if ((int)a->held[i] > last)
            return a->held[i];
    return -1;
}

static int arp_below(const easel_arp_t *a, int last)   /* the first held note below last, or -1 */
{
    uint32_t i;
    for (i = a->n; i > 0u; i--)
        if ((int)a->held[i - 1u] < last)
            return a->held[i - 1u];
    return -1;
}

int easel_arp_step(easel_arp_t *a, easel_arp_mode_t mode)
{
    int v = -1, lo, hi;
    if (!a->n || (uint32_t)mode == (uint32_t)EASEL_ARP_OFF || (uint32_t)mode >= (uint32_t)EASEL_ARP_MODES)
        return -1;
    lo = a->held[0];
    hi = a->held[a->n - 1u];
    switch (mode) {
    case EASEL_ARP_UP:
        v = a->last < 0 ? lo : arp_above(a, a->last);
        if (v < 0)
            v = lo;
        break;
    case EASEL_ARP_DOWN:
        v = a->last < 0 ? hi : arp_below(a, a->last);
        if (v < 0)
            v = hi;
        break;
    case EASEL_ARP_UPDOWN:
        if (a->last < 0) {
            v = lo;
            a->dir = 1;
            break;
        }
        v = a->dir > 0 ? arp_above(a, a->last) : arp_below(a, a->last);
        if (v < 0) {                     /* past an end: turn round (the end itself is not played twice) */
            a->dir = (int8_t)-a->dir;
            v = a->dir > 0 ? arp_above(a, a->last) : arp_below(a, a->last);
            if (v < 0)                   /* one note held */
                v = lo;
        }
        break;
    default: {                           /* RANDOM: xorshift32 */
        uint32_t x = a->rng;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        a->rng = x;
        {                                /* 24 bits as 0..1 (exact), times n: no integer division on the device */
            uint32_t k = (uint32_t)((float)(x >> 8) * (1.0f / 16777216.0f) * (float)a->n);
            v = a->held[k < a->n ? k : a->n - 1u];
        }
        break;
    }
    }
    a->last = (int16_t)v;
    return v;
}
