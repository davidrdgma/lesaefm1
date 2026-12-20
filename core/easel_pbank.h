/* SPDX-License-Identifier: MPL-2.0 */
/* EASEL core: the pattern bank's bytes (task 08). Pure C99, no libc, no malloc: field by field, little-endian.
 *
 * A BANK (EASEL_PB_BANK_BYTES, one store object): a 16-byte header ('E' 'P' 'P' 'B', version, its index, slots a bank,
 * a slot's size (2), 0 x 3, the header's CRC-32), then EASEL_PB_PER_BANK slots of EASEL_PB_SLOT bytes:
 *   0   'S' (0: an empty slot, every byte 0)
 *   1   0
 *   2   len  uint16                   the pattern's record (core/easel_pattern: easel_pat_pack), 10..394 bytes
 *   4   CRC-32 (zlib) of the record
 *   8   the record, then 0 to the slot's end (checked: a byte set there is damage)
 * 16 + 8 x 404 = 3248 B: under the store's 3840, and under 3584 (a sector's bytes 0xF00.. stay erased), as the preset
 * banks. Decoding checks the structure (the marker, the length, the CRC, easel_pat_unpack's own checks); MODE,
 * DIVISION and TEMPO's ranges are the app's. A bank of a newer version is not this firmware's: refused (never written
 * over: its patterns may be a newer firmware's). */
#ifndef EASEL_PBANK_H
#define EASEL_PBANK_H
#include <stdint.h>
#include "easel_pattern.h"

#define EASEL_PB_VERSION    1u
#define EASEL_PB_PER_BANK   8u
#define EASEL_PB_SLOT       404u
#define EASEL_PB_HEAD       16u
#define EASEL_PB_BANK_BYTES (EASEL_PB_HEAD + EASEL_PB_PER_BANK * EASEL_PB_SLOT)

enum { EASEL_PB_OK = 0, EASEL_PB_EMPTY = 1, EASEL_PB_BAD = 2 };   /* (the preset slots' values: EASEL_PR_OK ..) */

void easel_pb_init(uint8_t *bank, uint32_t index);                      /* a header, every slot empty */
int  easel_pb_check(const uint8_t *bank, uint32_t len, uint32_t index);   /* 1: a bank of ours, this index */
int  easel_pb_get(const uint8_t *bank, uint32_t slot, easel_pattern_t *p, easel_pat_cfg_t *c);   /* OK / EMPTY / BAD
                                                                       * (p, c: what was read: use them only for OK) */
void easel_pb_put(uint8_t *bank, uint32_t slot, const easel_pattern_t *p, const easel_pat_cfg_t *c);
void easel_pb_clear(uint8_t *bank, uint32_t slot);                      /* the slot empty */
uint32_t easel_pb_crc(const easel_pattern_t *p, const easel_pat_cfg_t *c, uint8_t *scratch);   /* the record's
                                                                       * CRC-32, as a slot would hold the pattern (EDITED:
                                                                       * it differs); scratch: EASEL_PAT_REC_MAX bytes */
#endif
