/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: the pattern bank's bytes (core/easel_pbank, task 08): round trips (none, one, 64 notes; every MODE,
 * DIVISION, TEMPO byte kept), the slots apart (writing one leaves the others' bytes), empty and cleared slots, every
 * single-bit error in a slot caught, the header's checks (magic, version: a newer one refused, index, sizes, CRC),
 * the record's CRC as the slot holds it, random fuzz (nothing invalid ever decodes). */
#include <string.h>
#include "test_util.h"
#include "../easel_pbank.h"
#include "../easel_preset.h"

static void fill(easel_pattern_t *p, uint32_t n, uint32_t k)   /* n notes in order, apart, from k */
{
    uint32_t i;
    easel_pat_clear(p, 64u);
    for (i = 0; i < n; i++) {
        p->ev[i].t = (uint16_t)(i * EASEL_PAT_SUB + (i + k) % 7u);   /* a note a step, within it */
        p->ev[i].len = (uint16_t)(1u + (i + k) % (EASEL_PAT_SUB - 8u));
        p->ev[i].note = (uint8_t)((i * 7u + k) % 128u);
        p->ev[i].vel = (uint8_t)(1u + (i * 13u + k) % 127u);
    }
    p->n = (uint8_t)n;
    p->steps = (uint8_t)(1u + (n + k) % 64u);
    if (p->steps < n)
        p->steps = (uint8_t)n;
}

static int same(const easel_pattern_t *a, const easel_pattern_t *b)
{
    uint32_t i;
    if (a->n != b->n || a->steps != b->steps)
        return 0;
    for (i = 0; i < a->n; i++)
        if (a->ev[i].t != b->ev[i].t || a->ev[i].len != b->ev[i].len || a->ev[i].note != b->ev[i].note ||
            a->ev[i].vel != b->ev[i].vel)
            return 0;
    return 1;
}

static uint8_t bk[EASEL_PB_BANK_BYTES], bk2[EASEL_PB_BANK_BYTES], scr[EASEL_PAT_REC_MAX];

int main(void)
{
    easel_pattern_t p, q;
    easel_pat_cfg_t c, d;
    uint32_t i, s, bit, n, caught = 0, flips = 0, fuzz_ok = 0;

    TU_CHECK(EASEL_PB_BANK_BYTES == 3248u && EASEL_PB_BANK_BYTES <= 3584u, "bank size %u", (unsigned)EASEL_PB_BANK_BYTES);
    TU_CHECK(8u + EASEL_PAT_REC_MAX <= EASEL_PB_SLOT, "a full record fits a slot");

    /* a new bank: its header, every slot empty */
    easel_pb_init(bk, 5u);
    TU_CHECK(easel_pb_check(bk, EASEL_PB_BANK_BYTES, 5u), "a new bank checks");
    TU_CHECK(!easel_pb_check(bk, EASEL_PB_BANK_BYTES, 4u), "another index refused");
    TU_CHECK(!easel_pb_check(bk, EASEL_PB_BANK_BYTES - 1u, 5u), "a short bank refused");
    for (s = 0; s < EASEL_PB_PER_BANK; s++)
        TU_CHECK(easel_pb_get(bk, s, &p, &c) == EASEL_PB_EMPTY, "slot %u empty", (unsigned)s);

    /* round trips: none, one, 64 notes; each slot its own; the others untouched */
    for (s = 0; s < EASEL_PB_PER_BANK; s++) {
        uint32_t cnt = s == 0 ? 0u : s == 1 ? 1u : s == 2 ? 64u : 3u + s * 7u;
        fill(&p, cnt, s);
        TU_CHECK(easel_pat_valid(&p), "the test's pattern %u is valid", (unsigned)s);
        c.mode = (uint8_t)(s & 1u), c.div = (uint8_t)(s % 6u), c.tempo = (uint8_t)(40u + s * 25u);
        memcpy(bk2, bk, sizeof bk);
        easel_pb_put(bk, s, &p, &c);
        for (i = 0; i < EASEL_PB_BANK_BYTES; i++)
            if (i < EASEL_PB_HEAD + s * EASEL_PB_SLOT || i >= EASEL_PB_HEAD + (s + 1u) * EASEL_PB_SLOT)
                if (bk[i] != bk2[i]) {
                    TU_CHECK(0, "slot %u's write touched byte %u", (unsigned)s, (unsigned)i);
                    break;
                }
        TU_CHECK(easel_pb_get(bk, s, &q, &d) == EASEL_PB_OK, "slot %u back", (unsigned)s);
        TU_CHECK(same(&p, &q) && d.mode == c.mode && d.div == c.div && d.tempo == c.tempo, "slot %u as written", (unsigned)s);
        TU_CHECK(easel_pb_crc(&q, &d, scr) == easel_pb_crc(&p, &c, scr), "slot %u's CRC as written", (unsigned)s);
        {
            const uint8_t *r = bk + EASEL_PB_HEAD + s * EASEL_PB_SLOT;
            uint32_t len = (uint32_t)r[2] | (uint32_t)r[3] << 8;
            TU_CHECK(len == EASEL_PAT_REC_HEAD + 6u * cnt, "slot %u's length", (unsigned)s);
            TU_CHECK(easel_pb_crc(&p, &c, scr) == easel_pr_crc32(r + 8, len), "the CRC is the record's");
        }
    }
    TU_CHECK(easel_pb_check(bk, EASEL_PB_BANK_BYTES, 5u), "the header kept");

    /* every single-bit error in a written slot: never decoded as a pattern (BAD) */
    for (s = 1; s < 3u; s++)
        for (bit = 0; bit < EASEL_PB_SLOT * 8u; bit++) {
            uint8_t *b = bk + EASEL_PB_HEAD + s * EASEL_PB_SLOT;
            b[bit / 8u] ^= (uint8_t)(1u << (bit % 8u));
            flips++;
            if (easel_pb_get(bk, s, &q, &d) == EASEL_PB_BAD)
                caught++;
            b[bit / 8u] ^= (uint8_t)(1u << (bit % 8u));
        }
    TU_CHECK(caught == flips, "single-bit errors caught: %u of %u", (unsigned)caught, (unsigned)flips);
    /* an empty slot with one bit set: damaged, not empty */
    easel_pb_clear(bk, 7u);
    TU_CHECK(easel_pb_get(bk, 7u, &q, &d) == EASEL_PB_EMPTY, "cleared: empty");
    bk[EASEL_PB_HEAD + 7u * EASEL_PB_SLOT + 100u] = 1u;
    TU_CHECK(easel_pb_get(bk, 7u, &q, &d) == EASEL_PB_BAD, "an empty slot written over: damaged");
    easel_pb_clear(bk, 7u);

    /* the header: each byte's change refused (a newer version too); the slots never matter to it */
    for (i = 0; i < EASEL_PB_HEAD; i++) {
        bk[i] ^= 0x01u;
        TU_CHECK(!easel_pb_check(bk, EASEL_PB_BANK_BYTES, 5u), "header byte %u changed: refused", (unsigned)i);
        bk[i] ^= 0x01u;
    }
    memcpy(bk2, bk, sizeof bk);
    bk2[4] = (uint8_t)(EASEL_PB_VERSION + 1u);   /* a newer firmware's, its CRC right: still refused */
    {
        uint32_t cr = easel_pr_crc32(bk2, 12);
        bk2[12] = (uint8_t)cr, bk2[13] = (uint8_t)(cr >> 8), bk2[14] = (uint8_t)(cr >> 16), bk2[15] = (uint8_t)(cr >> 24);
    }
    TU_CHECK(!easel_pb_check(bk2, EASEL_PB_BANK_BYTES, 5u), "a newer version refused");

    /* fuzz: random bytes in a slot marked as one: decoded only as a valid pattern */
    for (n = 0; n < 200000u; n++) {
        uint8_t *b = bk2 + EASEL_PB_HEAD;
        uint32_t len = EASEL_PAT_REC_HEAD + 6u * (tu_rand() % 66u), cr;
        if (len > EASEL_PAT_REC_MAX)
            len = EASEL_PAT_REC_MAX;
        for (i = 0; i < EASEL_PB_SLOT; i++)   /* (past the record: 0, as a slot written keeps it) */
            b[i] = i < 8u + len ? (uint8_t)tu_rand() : 0u;
        b[0] = 'S', b[1] = 0;
        b[2] = (uint8_t)len, b[3] = (uint8_t)(len >> 8);
        b[8] = 'E', b[9] = 'P', b[10] = 'A', b[11] = 'T', b[12] = EASEL_PAT_VERSION;
        b[17] = (uint8_t)((len - EASEL_PAT_REC_HEAD) / 6u);
        if (n & 1u) {                         /* (half: steps small, notes sorted-ish: more of them valid) */
            b[16] = (uint8_t)(1u + tu_rand() % 64u);
        }
        cr = easel_pr_crc32(b + 8, len);
        b[4] = (uint8_t)cr, b[5] = (uint8_t)(cr >> 8), b[6] = (uint8_t)(cr >> 16), b[7] = (uint8_t)(cr >> 24);
        if (easel_pb_get(bk2, 0, &q, &d) == EASEL_PB_OK) {
            TU_CHECK(easel_pat_valid(&q), "fuzz %u: only a valid pattern decodes", (unsigned)n);
            fuzz_ok++;
        }
    }
    printf("test_pbank: %u single-bit errors caught, fuzz decoded %u (all valid)\n", (unsigned)caught,
           (unsigned)fuzz_ok);
    printf(tu_fail ? "test_pbank: FAIL\n" : "test_pbank: all ok\n");
    return tu_fail;
}
