#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# The host compiler with AddressSanitizer and UndefinedBehaviorSanitizer, any error fatal (tools/run_proto.sh step 14:
# CC=tools/cc_san.sh for fm1-base's tools/build.py --host). CC_REAL: the compiler under it (default cc); SAN_EXTRA:
# more flags (word-split).
exec "${CC_REAL:-cc}" -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g ${SAN_EXTRA:-} "$@"
