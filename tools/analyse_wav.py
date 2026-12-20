#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""analyse_wav.py FILE.wav EXPECTED_HZ [TOL_HZ]: frequency by interpolated zero crossings (skips the first 100 ms).
EXPECTED_HZ = 0: the file must be silent (peak below 4 of 32767)."""
import sys, wave, struct
f, exp = sys.argv[1], float(sys.argv[2]); tol = float(sys.argv[3]) if len(sys.argv) > 3 else 0.05
w = wave.open(f); n = w.getnframes(); sr = w.getframerate()
d = struct.unpack('<%dh' % (n * w.getnchannels()), w.readframes(n))
s = d[0::w.getnchannels()][sr // 10:]
pk = max(abs(x) for x in s)
if exp == 0:
    ok = pk < 4
    print("%s: peak %d/32767 (expected silence) %s" % (f, pk, "ok" if ok else "FAIL"))
    sys.exit(0 if ok else 1)
xs = [i - 1 + (-s[i - 1]) / (s[i] - s[i - 1]) for i in range(1, len(s)) if s[i - 1] < 0 <= s[i]]
hz = (len(xs) - 1) * sr / (xs[-1] - xs[0])
ok = abs(hz - exp) <= tol and pk > 100
print("%s: %.4f Hz (expected %.4f, tol %.3f) peak %d/32767 %s" % (f, hz, exp, tol, pk, "ok" if ok else "FAIL"))
sys.exit(0 if ok else 1)
