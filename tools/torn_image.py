#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""A power cut in the middle of a SAVE, as a flash image: python3 torn_image.py OLD.img NEW.img OUT.img OFFSET MODE

OLD and NEW: the simulator's flash_dump before and after one save of the store object at OFFSET (hex, its copy A:
fm1-base's device/storage.c layout, a 32-byte header at 0, the payload from 256, as host/plat_host.c dumps it). OUT:
OLD, with that object's copy B as the save had left it when the power went (storage.c writes the payload first, the
header last, with seq one up):
  noheader    the payload half programmed (the rest still erased), the header not yet written (all 0xFF)
  badpayload  the header written (seq 2, its CRC right) over a payload half programmed (the payload's CRC wrong)
Either way the store keeps copy A, the save before (what this checks, with the simulator's flash_load and reboot)."""
import struct
import sys
import zlib

if len(sys.argv) != 6 or sys.argv[5] not in ('noheader', 'badpayload'):
    raise SystemExit(__doc__)
old = bytearray(open(sys.argv[1], 'rb').read())
new = open(sys.argv[2], 'rb').read()
off, mode = int(sys.argv[4], 16), sys.argv[5]
if len(old) != 0x100000 or len(new) != 0x100000:
    raise SystemExit('not 1 MiB images')
a = new[off:off + 0x1000]                          # the new copy, as the dump wrote it (copy A, seq 1)
magic, typ, slot, seq, length, crc = struct.unpack_from('<IHHIII', a, 0)
if magic != 0x30583058 or length > 3840:
    raise SystemExit('no store object at 0x%x in NEW' % off)
b = bytearray(b'\xff' * 0x1000)
half = 256 + length // 2
b[256:half] = a[256:half]                          # the payload, half programmed
if mode == 'badpayload':                           # the header too: seq 2, slot 1, its own CRC right
    hdr = bytearray(a[0:32])
    struct.pack_into('<HI', hdr, 6, 1, 2)
    struct.pack_into('<I', hdr, 28, zlib.crc32(bytes(hdr[0:28])) & 0xFFFFFFFF)
    b[0:32] = hdr
old[off + 0x1000:off + 0x2000] = b
open(sys.argv[3], 'wb').write(old)
print('%s: 0x%x copy B torn (%s, %d of %d payload bytes)' % (sys.argv[3], off, mode, half - 256, length))
