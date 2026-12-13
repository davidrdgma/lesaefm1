/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: a preset as bytes. See easel_preset.h. */
#include "easel_preset.h"

uint32_t easel_pr_crc32(const uint8_t *p, uint32_t n)   /* zlib's CRC-32, 4 bits a step (as fm1-base's storage) */
{
    static const uint32_t T[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
        0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu, 0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu};
    uint32_t c = 0xFFFFFFFFu;
    while (n--) {
        c ^= *p++;
        c = (c >> 4) ^ T[c & 15u];
        c = (c >> 4) ^ T[c & 15u];
    }
    return ~c;
}

static void wr16(uint8_t *p, int32_t v) { p[0] = (uint8_t)((uint32_t)v & 0xFFu); p[1] = (uint8_t)(((uint32_t)v >> 8) & 0xFFu); }
static int32_t rd16(const uint8_t *p) { return (int32_t)(int16_t)(uint16_t)(p[0] | (uint32_t)p[1] << 8); }
static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static uint32_t rd32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static int name_char_ok(uint8_t c) { return c >= ' ' && c <= '_'; }

void easel_pr_name_clean(char *name)          /* lower case up, anything else the faces lack a space; 0 past the end */
{
    uint32_t i, end = 0;
    for (i = 0; i < EASEL_PR_NAME; i++) {
        uint8_t c = (uint8_t)name[i];
        if (!c || end) {
            end = 1;
            name[i] = 0;
            continue;
        }
        if (c >= 'a' && c <= 'z')
            c = (uint8_t)(c - 32);
        name[i] = (char)(name_char_ok(c) ? c : ' ');
    }
    for (i = EASEL_PR_NAME_MAX; i < EASEL_PR_NAME; i++)   /* (kept to what is shown and edited) */
        name[i] = 0;
}

void easel_pr_encode_empty(uint8_t *rec)
{
    uint32_t i;
    for (i = 0; i < EASEL_PR_BODY; i++)
        rec[i] = 0;
    wr32(rec + EASEL_PR_BODY, easel_pr_crc32(rec, EASEL_PR_BODY));
}

void easel_pr_encode(const easel_preset_t *pr, uint8_t *rec)
{
    uint32_t i, j, n = pr->nparams <= EASEL_PR_PARAMS ? pr->nparams : EASEL_PR_PARAMS;
    uint8_t *q;
    for (i = 0; i < EASEL_PR_BODY; i++)
        rec[i] = 0;
    rec[0] = 'E';
    rec[1] = 'P';
    rec[2] = (uint8_t)EASEL_PR_VERSION;
    rec[3] = 1u;
    for (i = 0; i < EASEL_PR_NAME_MAX && pr->name[i]; i++)
        rec[4 + i] = name_char_ok((uint8_t)pr->name[i]) ? (uint8_t)pr->name[i] : (uint8_t)' ';
    rec[20] = (uint8_t)n;
    for (i = 0; i < n; i++)
        wr16(rec + 22 + 2 * i, pr->p[i]);
    rec[150] = pr->wave;
    rec[151] = (uint8_t)(pr->seq_pulses & 0x1Fu);
    for (i = 0, q = rec + 152; i < EASEL_PR_CORDS; i++, q += 4) {
        q[0] = pr->cord[i].src;
        q[1] = pr->cord[i].dst;
        q[2] = pr->cord[i].state;
        q[3] = (uint8_t)pr->cord[i].depth;
    }
    for (i = 0, q = rec + 216; i < EASEL_PR_MACROS; i++)
        for (j = 0; j < EASEL_PR_ASSIGN; j++, q += 2) {
            q[0] = pr->as[i][j].target;
            q[1] = (uint8_t)pr->as[i][j].depth;
        }
    for (i = 0; i < EASEL_PR_MACROS; i++)
        rec[248 + i] = pr->mpos[i];
    wr32(rec + 252, pr->seed);
    wr32(rec + EASEL_PR_BODY, easel_pr_crc32(rec, EASEL_PR_BODY));
}

static int rec_valid(const uint8_t *rec)     /* the structure, every field's own range: 1 ok */
{
    uint32_t i, past = 0;
    if (rec[0] != 'E' || rec[1] != 'P' || rec[2] == 0 || rec[2] > EASEL_PR_VERSION || rec[3] != 1u || rec[21] != 0 ||
        rec[20] > EASEL_PR_PARAMS || (rec[151] & 0xE0u))
        return 0;
    for (i = 0; i < EASEL_PR_NAME; i++) {    /* the faces' characters, then 0s only */
        uint8_t c = rec[4 + i];
        if (!c)
            past = 1;
        else if (past || i >= EASEL_PR_NAME_MAX || !name_char_ok(c))
            return 0;
    }
    for (i = 0; i < EASEL_PR_CORDS; i++) {
        const uint8_t *q = rec + 152 + 4 * i;
        int32_t d = (int8_t)q[3];
        if (q[0] >= EASEL_PR_SRCS || q[1] >= EASEL_PR_DSTS || q[2] >= EASEL_PR_STATES || d < -100 || d > 100)
            return 0;
    }
    for (i = 0; i < EASEL_PR_MACROS * EASEL_PR_ASSIGN; i++) {
        const uint8_t *q = rec + 216 + 2 * i;
        int32_t d = (int8_t)q[1];
        if (q[0] > EASEL_PR_PARAMS || d < -100 || d > 100)
            return 0;
    }
    for (i = 0; i < EASEL_PR_MACROS; i++)
        if (rec[248 + i] > 100u)
            return 0;
    return 1;
}

int easel_pr_decode(const uint8_t *rec, easel_preset_t *pr)
{                                              /* checked first, whole: pr is written only for a good record (no copy
                                                * on the stack: the core links no stack protector) */
    uint32_t i, j, n;
    const uint8_t *q;
    if (rd32(rec + EASEL_PR_BODY) != easel_pr_crc32(rec, EASEL_PR_BODY))
        return EASEL_PR_BAD;                  /* (an empty slot is written with its CRC too) */
    if (rec[0] == 0 && rec[1] == 0 && rec[3] == 0)
        return EASEL_PR_EMPTY;
    if (!rec_valid(rec))
        return EASEL_PR_BAD;
    n = rec[20];
    for (i = 0; i < EASEL_PR_NAME; i++)
        pr->name[i] = (char)rec[4 + i];
    pr->nparams = (uint8_t)n;
    for (i = 0; i < EASEL_PR_PARAMS; i++)
        pr->p[i] = (int16_t)(i < n ? rd16(rec + 22 + 2 * i) : 0);
    pr->wave = rec[150];
    pr->seq_pulses = rec[151];
    for (i = 0, q = rec + 152; i < EASEL_PR_CORDS; i++, q += 4) {
        pr->cord[i].src = q[0];
        pr->cord[i].dst = q[1];
        pr->cord[i].state = q[2];
        pr->cord[i].depth = (int8_t)q[3];
    }
    for (i = 0, q = rec + 216; i < EASEL_PR_MACROS; i++)
        for (j = 0; j < EASEL_PR_ASSIGN; j++, q += 2) {
            pr->as[i][j].target = q[0];
            pr->as[i][j].depth = (int8_t)q[1];
        }
    for (i = 0; i < EASEL_PR_MACROS; i++)
        pr->mpos[i] = rec[248 + i];
    pr->seed = rd32(rec + 252);
    return EASEL_PR_OK;
}

void easel_pr_bank_init(uint8_t *bank, uint32_t index)
{
    uint32_t i;
    for (i = 0; i < EASEL_PR_BANK_HEAD; i++)
        bank[i] = 0;
    bank[0] = 'E';
    bank[1] = 'P';
    bank[2] = 'B';
    bank[3] = 'K';
    bank[4] = (uint8_t)EASEL_PR_VERSION;
    bank[5] = (uint8_t)index;
    bank[6] = (uint8_t)EASEL_PR_PER_BANK;
    wr16(bank + 7, (int32_t)EASEL_PR_REC);
    wr32(bank + 12, easel_pr_crc32(bank, 12));
    for (i = 0; i < EASEL_PR_PER_BANK; i++)
        easel_pr_encode_empty(easel_pr_bank_rec(bank, i));
}

int easel_pr_bank_check(const uint8_t *bank, uint32_t len, uint32_t index)
{
    return len == EASEL_PR_BANK_BYTES && bank[0] == 'E' && bank[1] == 'P' && bank[2] == 'B' && bank[3] == 'K' &&
           bank[4] >= 1u && bank[4] <= EASEL_PR_VERSION && bank[5] == index && bank[6] == EASEL_PR_PER_BANK &&
           rd16(bank + 7) == (int32_t)EASEL_PR_REC && bank[9] == 0 && bank[10] == 0 && bank[11] == 0 &&
           rd32(bank + 12) == easel_pr_crc32(bank, 12);
}

uint8_t *easel_pr_bank_rec(uint8_t *bank, uint32_t slot)
{
    return bank + EASEL_PR_BANK_HEAD + (slot < EASEL_PR_PER_BANK ? slot : 0u) * EASEL_PR_REC;
}
