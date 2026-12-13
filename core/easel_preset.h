/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: a preset as bytes. Pure C99, no libc, no libm, no malloc: what is stored is written and read field by
 * field (little-endian), never a struct's memory, never a DSP structure or a buffer of audio.
 *
 * A RECORD (EASEL_PR_REC bytes):
 *   0   'E' 'P'                       magic (0 0: an empty slot)
 *   2   version                       EASEL_PR_VERSION; a newer one is refused (BAD), never guessed at
 *   3   flags                         bit 0: a preset is here
 *   4   name[16]                      ' '..'_' (the faces' characters), 0-padded; at most EASEL_PR_NAME_MAX shown
 *   20  nparams                       how many parameters follow (<= EASEL_PR_PARAMS); the ones past it: the app's INIT
 *   21  0
 *   22  params[64]  int16             the parameters by number (the app's table: a number never changes meaning)
 *   150 wave, seq pulses (5 bits)
 *   152 cords[16]: src, dst, state, depth (int8, %)        the modulation matrix's table
 *   216 macros[4][4]: target, depth (int8, %)               target 0: none, else the parameter's number + 1
 *   248 macro positions[4] (0..100)
 *   252 random seed  uint32
 *   256 CRC-32 (zlib) of bytes 0..255
 * A BANK (EASEL_PR_BANK_BYTES, one store object): a 16-byte header ('E' 'P' 'B' 'K', version, its index, records a
 * bank, the record's size (2), 0 x 3, the header's CRC-32), then EASEL_PR_PER_BANK records. 13 x 260 + 16 = 3396 B:
 * under the store's 3840, and under 3584 (a sector's bytes 0xF00.. stay erased: no update record can be read there).
 * Decoding checks the structure (magic, version, CRC, the counts, each cord and macro field's own range, the name's
 * characters); the parameters' ranges are the app's (it clamps them as it applies them). */
#ifndef EASEL_PRESET_H
#define EASEL_PRESET_H
#include <stdint.h>

#define EASEL_PR_VERSION    1u
#define EASEL_PR_NAME       16u           /* bytes kept */
#define EASEL_PR_NAME_MAX   12u           /* characters shown and edited */
#define EASEL_PR_PARAMS     64u
#define EASEL_PR_CORDS      16u
#define EASEL_PR_MACROS     4u
#define EASEL_PR_ASSIGN     4u            /* targets a macro */
#define EASEL_PR_SRCS       9u            /* the matrix's sources, destinations, slot states (as the app's) */
#define EASEL_PR_DSTS       8u
#define EASEL_PR_STATES     3u
#define EASEL_PR_REC        260u
#define EASEL_PR_BODY       256u          /* the bytes the CRC covers */
#define EASEL_PR_PER_BANK   13u
#define EASEL_PR_BANK_HEAD  16u
#define EASEL_PR_BANK_BYTES (EASEL_PR_BANK_HEAD + EASEL_PR_PER_BANK * EASEL_PR_REC)

enum { EASEL_PR_OK = 0, EASEL_PR_EMPTY = 1, EASEL_PR_BAD = 2 };

typedef struct {
    uint8_t src, dst, state;
    int8_t  depth;                        /* -100..100 % */
} easel_pr_cord_t;
typedef struct {
    uint8_t target;                       /* 0: none; else a parameter's number + 1 */
    int8_t  depth;                        /* -100..100 % */
} easel_pr_assign_t;
typedef struct {
    char              name[EASEL_PR_NAME];
    uint8_t           nparams;
    int16_t           p[EASEL_PR_PARAMS];
    uint8_t           wave, seq_pulses;
    easel_pr_cord_t   cord[EASEL_PR_CORDS];
    easel_pr_assign_t as[EASEL_PR_MACROS][EASEL_PR_ASSIGN];
    uint8_t           mpos[EASEL_PR_MACROS];
    uint32_t          seed;
} easel_preset_t;

uint32_t easel_pr_crc32(const uint8_t *p, uint32_t n);
void easel_pr_encode(const easel_preset_t *pr, uint8_t *rec);          /* EASEL_PR_REC bytes */
void easel_pr_encode_empty(uint8_t *rec);
int  easel_pr_decode(const uint8_t *rec, easel_preset_t *pr);         /* EASEL_PR_OK / _EMPTY / _BAD (pr untouched) */
void easel_pr_name_clean(char *name);                                  /* the faces' characters, upper case, padded */
void easel_pr_bank_init(uint8_t *bank, uint32_t index);               /* a header, every slot empty */
int  easel_pr_bank_check(const uint8_t *bank, uint32_t len, uint32_t index);   /* 1: a bank of ours, this index */
uint8_t *easel_pr_bank_rec(uint8_t *bank, uint32_t slot);
#endif
