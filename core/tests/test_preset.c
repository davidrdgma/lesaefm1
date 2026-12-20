/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: the preset's bytes (core/easel_preset): round trips at the limits, every single-bit error caught, empty
 * slots, versions, ranges, names, banks, random fuzz (nothing out of range ever decodes). */
#include <string.h>
#include "test_util.h"
#include "../easel_preset.h"

static void fill(easel_preset_t *p, uint32_t k)   /* a preset with every field set, from k */
{
    uint32_t i, j;
    memset(p, 0, sizeof *p);
    strcpy(p->name, k & 1u ? "TEST PRESET" : "A_Z0-9 +./");
    easel_pr_name_clean(p->name);
    p->nparams = EASEL_PR_PARAMS;
    for (i = 0; i < EASEL_PR_PARAMS; i++)
        p->p[i] = (int16_t)(i & 1u ? -32768 + (int32_t)(i * 7u + k) : 32767 - (int32_t)(i * 13u + k));
    p->wave = (uint8_t)(k % 4u);
    p->seq_pulses = (uint8_t)(k & 0x1Fu);
    for (i = 0; i < EASEL_PR_CORDS; i++) {
        p->cord[i].src = (uint8_t)((i + k) % EASEL_PR_SRCS);
        p->cord[i].dst = (uint8_t)((i * 3u + k) % EASEL_PR_DSTS);
        p->cord[i].state = (uint8_t)((i + k) % EASEL_PR_STATES);
        p->cord[i].depth = (int8_t)(i & 1u ? -100 : 100);
    }
    for (i = 0; i < EASEL_PR_MACROS; i++)
        for (j = 0; j < EASEL_PR_ASSIGN; j++) {
            p->as[i][j].target = (uint8_t)((i * 4u + j + k) % (EASEL_PR_PARAMS + 1u));
            p->as[i][j].depth = (int8_t)((int32_t)((i + j + k) % 201u) - 100);
        }
    for (i = 0; i < EASEL_PR_MACROS; i++)
        p->mpos[i] = (uint8_t)((i * 33u + k) % 101u);
    p->seed = 0xDEADBEEFu ^ k;
}

static int same(const easel_preset_t *a, const easel_preset_t *b)
{
    uint32_t i, j;
    if (memcmp(a->name, b->name, EASEL_PR_NAME) || a->nparams != b->nparams || a->wave != b->wave ||
        a->seq_pulses != b->seq_pulses || a->seed != b->seed)
        return 0;
    for (i = 0; i < a->nparams; i++)
        if (a->p[i] != b->p[i])
            return 0;
    for (i = 0; i < EASEL_PR_CORDS; i++)
        if (memcmp(&a->cord[i], &b->cord[i], sizeof a->cord[i]))
            return 0;
    for (i = 0; i < EASEL_PR_MACROS; i++) {
        if (a->mpos[i] != b->mpos[i])
            return 0;
        for (j = 0; j < EASEL_PR_ASSIGN; j++)
            if (a->as[i][j].target != b->as[i][j].target || a->as[i][j].depth != b->as[i][j].depth)
                return 0;
    }
    return 1;
}

static void fix_crc(uint8_t *rec)
{
    uint32_t c = easel_pr_crc32(rec, EASEL_PR_BODY);
    rec[256] = (uint8_t)c; rec[257] = (uint8_t)(c >> 8); rec[258] = (uint8_t)(c >> 16); rec[259] = (uint8_t)(c >> 24);
}

static void t_roundtrip(void)
{
    uint32_t k;
    uint8_t rec[EASEL_PR_REC];
    easel_preset_t a, b;
    TU_CHECK(easel_pr_crc32((const uint8_t *)"123456789", 9) == 0xCBF43926u, "CRC-32 check value");
    for (k = 0; k < 400; k++) {
        fill(&a, k);
        easel_pr_encode(&a, rec);
        memset(&b, 0x5A, sizeof b);
        TU_CHECK(easel_pr_decode(rec, &b) == EASEL_PR_OK && same(&a, &b), "round trip %u", (unsigned)k);
    }
    printf("round trips: 400 presets, every field at its limits (int16 -32768 / 32767, depths -100 / 100): equal\n");
}

static void t_bit_errors(void)
{
    uint8_t rec[EASEL_PR_REC], bad[EASEL_PR_REC];
    easel_preset_t a, b;
    uint32_t bit, caught = 0;
    fill(&a, 7u);
    easel_pr_encode(&a, rec);
    for (bit = 0; bit < EASEL_PR_REC * 8u; bit++) {
        memcpy(bad, rec, sizeof rec);
        bad[bit / 8u] ^= (uint8_t)(1u << (bit % 8u));
        b = a;
        caught += easel_pr_decode(bad, &b) == EASEL_PR_BAD && same(&a, &b);   /* refused, and nothing written */
    }
    TU_CHECK(caught == EASEL_PR_REC * 8u, "every single-bit error refused: %u of %u", (unsigned)caught,
             (unsigned)(EASEL_PR_REC * 8u));
    printf("corruption: %u single-bit errors, every one refused (BAD), the destination untouched\n", (unsigned)caught);
}

static void t_empty_version_ranges(void)
{
    uint8_t rec[EASEL_PR_REC];
    easel_preset_t a, b;
    uint32_t i;
    easel_pr_encode_empty(rec);
    TU_CHECK(easel_pr_decode(rec, &b) == EASEL_PR_EMPTY, "empty");
    memset(rec, 0xFF, sizeof rec);
    TU_CHECK(easel_pr_decode(rec, &b) == EASEL_PR_BAD, "erased flash is not a preset");
    memset(rec, 0, sizeof rec);
    TU_CHECK(easel_pr_decode(rec, &b) == EASEL_PR_BAD, "zeros without a CRC");
    fill(&a, 3u);
    easel_pr_encode(&a, rec);
    rec[2] = EASEL_PR_VERSION + 1u;           /* a newer firmware's: refused, not guessed */
    fix_crc(rec);
    TU_CHECK(easel_pr_decode(rec, &b) == EASEL_PR_BAD, "newer version refused");
    rec[2] = 0;
    fix_crc(rec);
    TU_CHECK(easel_pr_decode(rec, &b) == EASEL_PR_BAD, "version 0 refused");
    {                                          /* each field past its range, the CRC made right: refused */
        static const struct { uint32_t at; uint8_t v; } BADS[] = {
            {20, EASEL_PR_PARAMS + 1u}, {21, 1}, {3, 2}, {151, 0x20}, {152, EASEL_PR_SRCS}, {153, EASEL_PR_DSTS},
            {154, EASEL_PR_STATES}, {155, (uint8_t)101}, {155, (uint8_t)(int8_t)-101}, {216, EASEL_PR_PARAMS + 1u},
            {217, 101}, {248, 101}, {4 + 12, 'A'}, {4, 0x7F}, {4, 'a'}};
        for (i = 0; i < sizeof BADS / sizeof BADS[0]; i++) {
            easel_pr_encode(&a, rec);
            rec[BADS[i].at] = BADS[i].v;
            fix_crc(rec);
            TU_CHECK(easel_pr_decode(rec, &b) == EASEL_PR_BAD, "field %u = %u refused", (unsigned)BADS[i].at,
                     (unsigned)BADS[i].v);
        }
        easel_pr_encode(&a, rec);              /* a name with a hole in it */
        rec[4 + 2] = 0;
        fix_crc(rec);
        TU_CHECK(easel_pr_decode(rec, &b) == EASEL_PR_BAD, "a name with a gap refused");
    }
    a.nparams = 10;                            /* an older layout's fewer parameters: the rest read 0 (the app: INIT) */
    easel_pr_encode(&a, rec);
    TU_CHECK(easel_pr_decode(rec, &b) == EASEL_PR_OK && b.nparams == 10 && b.p[9] == a.p[9] && b.p[10] == 0, "fewer");
    {
        char n[EASEL_PR_NAME] = {'m', 'y', ' ', 'p', 'a', 'd', '~', 1, 'x', 'y', 'z', 'w', 'v', 'u', 't', 's'};
        easel_pr_name_clean(n);
        TU_CHECK(!memcmp(n, "MY PAD  XYZW\0\0\0\0", EASEL_PR_NAME), "name cleaned: %.16s", n);
    }
    printf("empty, erased, newer / zero versions, 17 out-of-range fields, a name's gap: refused; fewer parameters: read\n");
}

static void t_banks(void)
{
    static uint8_t bank[EASEL_PR_BANK_BYTES];
    easel_preset_t a, b;
    uint32_t i;
    TU_CHECK(EASEL_PR_BANK_BYTES <= 3584u, "a bank keeps off a sector's bytes 0xF00.. (%u)", (unsigned)EASEL_PR_BANK_BYTES);
    easel_pr_bank_init(bank, 3);
    TU_CHECK(easel_pr_bank_check(bank, EASEL_PR_BANK_BYTES, 3), "bank ok");
    TU_CHECK(!easel_pr_bank_check(bank, EASEL_PR_BANK_BYTES, 2), "another index");
    TU_CHECK(!easel_pr_bank_check(bank, EASEL_PR_BANK_BYTES - 1u, 3), "short");
    for (i = 0; i < EASEL_PR_PER_BANK; i++)
        TU_CHECK(easel_pr_decode(easel_pr_bank_rec(bank, i), &b) == EASEL_PR_EMPTY, "slot %u empty", (unsigned)i);
    fill(&a, 11u);
    easel_pr_encode(&a, easel_pr_bank_rec(bank, 12));
    TU_CHECK(easel_pr_decode(easel_pr_bank_rec(bank, 12), &b) == EASEL_PR_OK && same(&a, &b), "last slot");
    TU_CHECK(easel_pr_decode(easel_pr_bank_rec(bank, 11), &b) == EASEL_PR_EMPTY, "its neighbour untouched");
    for (i = 0; i < 16; i++) {
        bank[i] ^= 0x10u;
        TU_CHECK(!easel_pr_bank_check(bank, EASEL_PR_BANK_BYTES, 3), "header byte %u", (unsigned)i);
        bank[i] ^= 0x10u;
    }
    printf("banks: %u bytes (13 records), header checked byte by byte, slots independent\n", (unsigned)EASEL_PR_BANK_BYTES);
}

static void t_fuzz(void)
{
    uint8_t rec[EASEL_PR_REC];
    easel_preset_t b;
    uint32_t k, i, j, ok = 0;
    for (k = 0; k < 200000u; k++) {            /* random bytes, the CRC made right: what decodes is in range */
        for (i = 0; i < EASEL_PR_REC; i++)
            rec[i] = (uint8_t)tu_rand();
        if (k & 1u) {                          /* shaped: in range, but for one field in eight (k & 2: off by one) */
            uint32_t off = (k & 2u) ? 1u : 0u;
            rec[0] = 'E'; rec[1] = 'P'; rec[2] = 1; rec[3] = 1; rec[21] = 0;
            rec[20] = (uint8_t)(rec[20] % (EASEL_PR_PARAMS + 1u + off)); rec[151] &= (uint8_t)(off ? 0x3Fu : 0x1Fu);
            for (i = 4; i < 20; i++)
                rec[i] = i < 16 ? (uint8_t)(' ' + rec[i] % 64u) : 0;
            for (i = 152; i < 216; i += 4) {
                rec[i] %= (uint8_t)(9u + off); rec[i + 1] %= (uint8_t)(8u + off); rec[i + 2] %= (uint8_t)(3u + off);
                rec[i + 3] = (uint8_t)(int8_t)((int32_t)(rec[i + 3] % (201u + 2u * off)) - 100 - (int32_t)off);
            }
            for (i = 216; i < 248; i += 2) {
                rec[i] %= (uint8_t)(65u + off); rec[i + 1] = (uint8_t)(int8_t)((int32_t)(rec[i + 1] % 201u) - 100);
            }
            for (i = 248; i < 252; i++)
                rec[i] %= (uint8_t)(101u + off);
        }
        fix_crc(rec);
        if (easel_pr_decode(rec, &b) != EASEL_PR_OK)
            continue;
        ok++;
        TU_CHECK(b.nparams <= EASEL_PR_PARAMS && b.seq_pulses < 32u, "counts");
        for (i = 0; i < EASEL_PR_CORDS; i++)
            TU_CHECK(b.cord[i].src < EASEL_PR_SRCS && b.cord[i].dst < EASEL_PR_DSTS && b.cord[i].state < EASEL_PR_STATES &&
                     b.cord[i].depth >= -100 && b.cord[i].depth <= 100, "cord");
        for (i = 0; i < EASEL_PR_MACROS; i++) {
            TU_CHECK(b.mpos[i] <= 100u, "position");
            for (j = 0; j < EASEL_PR_ASSIGN; j++)
                TU_CHECK(b.as[i][j].target <= EASEL_PR_PARAMS && b.as[i][j].depth >= -100 && b.as[i][j].depth <= 100, "macro");
        }
    }
    TU_CHECK(ok > 40000u, "most shaped ones decoded (%u)", (unsigned)ok);
    printf("fuzz: 200000 records of random bytes (half shaped to pass the magic): %u decoded, every field in range\n",
           (unsigned)ok);
}

int main(void)
{
    t_roundtrip();
    t_bit_errors();
    t_empty_version_ranges();
    t_banks();
    t_fuzz();
    if (tu_fail) { printf("preset test FAILED\n"); return 1; }
    printf("preset test ok\n");
    return 0;
}
