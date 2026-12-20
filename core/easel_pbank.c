/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: the pattern bank's bytes. See easel_pbank.h. */
#include "easel_pbank.h"
#include "easel_preset.h"                    /* easel_pr_crc32: the presets' CRC-32 (zlib) */

static void wr16(uint8_t *b, uint32_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)v;
    b[1] = (uint8_t)(v >> 8);
    b[2] = (uint8_t)(v >> 16);
    b[3] = (uint8_t)(v >> 24);
}
static uint32_t rd16(const uint8_t *b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8; }
static uint32_t rd32(const uint8_t *b)
{
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}
static uint8_t *slot_at(uint8_t *bank, uint32_t slot)
{
    return bank + EASEL_PB_HEAD + (slot < EASEL_PB_PER_BANK ? slot : 0u) * EASEL_PB_SLOT;
}

void easel_pb_init(uint8_t *bank, uint32_t index)
{
    uint32_t i;
    for (i = 0; i < EASEL_PB_BANK_BYTES; i++)
        bank[i] = 0;
    bank[0] = 'E';
    bank[1] = 'P';
    bank[2] = 'P';
    bank[3] = 'B';
    bank[4] = (uint8_t)EASEL_PB_VERSION;
    bank[5] = (uint8_t)index;
    bank[6] = (uint8_t)EASEL_PB_PER_BANK;
    wr16(bank + 7, EASEL_PB_SLOT);
    wr32(bank + 12, easel_pr_crc32(bank, 12));
}

int easel_pb_check(const uint8_t *bank, uint32_t len, uint32_t index)
{
    return len == EASEL_PB_BANK_BYTES && bank[0] == 'E' && bank[1] == 'P' && bank[2] == 'P' && bank[3] == 'B' &&
           bank[4] >= 1u && bank[4] <= EASEL_PB_VERSION && bank[5] == index && bank[6] == EASEL_PB_PER_BANK &&
           rd16(bank + 7) == EASEL_PB_SLOT && bank[9] == 0 && bank[10] == 0 && bank[11] == 0 &&
           rd32(bank + 12) == easel_pr_crc32(bank, 12);
}

int easel_pb_get(const uint8_t *bank, uint32_t slot, easel_pattern_t *p, easel_pat_cfg_t *c)
{
    const uint8_t *s = slot_at((uint8_t *)bank, slot);
    uint32_t len = rd16(s + 2), i;
    if (s[0] == 0) {                         /* empty: every byte 0 (else something wrote there: damaged) */
        for (i = 1; i < EASEL_PB_SLOT; i++)
            if (s[i])
                return EASEL_PB_BAD;
        return EASEL_PB_EMPTY;
    }
    if (s[0] != 'S' || s[1] != 0 || len < EASEL_PAT_REC_HEAD || len > EASEL_PAT_REC_MAX ||
        rd32(s + 4) != easel_pr_crc32(s + 8, len))
        return EASEL_PB_BAD;
    for (i = 8u + len; i < EASEL_PB_SLOT; i++)   /* the rest 0, as put leaves it (a bit there: damaged too) */
        if (s[i])
            return EASEL_PB_BAD;
    if (!easel_pat_unpack(p, c, s + 8, len) || len != EASEL_PAT_REC_HEAD + 6u * p->n)
        return EASEL_PB_BAD;                 /* (p: cleared by easel_pat_unpack, or as decoded: the caller's scratch) */
    return EASEL_PB_OK;
}

void easel_pb_put(uint8_t *bank, uint32_t slot, const easel_pattern_t *p, const easel_pat_cfg_t *c)
{
    uint8_t *s = slot_at(bank, slot);
    uint32_t i, n;
    for (i = 0; i < EASEL_PB_SLOT; i++)
        s[i] = 0;
    n = easel_pat_pack(p, c, s + 8);
    s[0] = 'S';
    wr16(s + 2, n);
    wr32(s + 4, easel_pr_crc32(s + 8, n));
}

void easel_pb_clear(uint8_t *bank, uint32_t slot)
{
    uint8_t *s = slot_at(bank, slot);
    uint32_t i;
    for (i = 0; i < EASEL_PB_SLOT; i++)
        s[i] = 0;
}

uint32_t easel_pb_crc(const easel_pattern_t *p, const easel_pat_cfg_t *c, uint8_t *scratch)
{
    return easel_pr_crc32(scratch, easel_pat_pack(p, c, scratch));
}
