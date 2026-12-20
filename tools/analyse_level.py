#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""analyse_level.py FILE.wav [from=MS] [win=MS] [CHECK=LO:HI ...]
The level of a WAV in windows (default 500 ms, from 0 ms), dBFS RMS of both channels (a full-scale sine = -3 dBFS):
  min   the quietest window (silence: very low)      max   the loudest
  full  the samples at +-32767 / -32768 (clipping)
An empty LO or HI is open. Exit 1 if a check fails."""
import sys, wave, struct, math


def main():
    f = sys.argv[1]
    opts, checks = {'from': 0.0, 'win': 500.0}, []
    for a in sys.argv[2:]:
        k, v = a.split('=')
        (checks.append((k, v)) if ':' in v else opts.__setitem__(k, float(v)))
    w = wave.open(f)
    n, c, sr = w.getnframes(), w.getnchannels(), w.getframerate()
    d = struct.unpack('<%dh' % (n * c), w.readframes(n))
    a, step = int(opts['from'] * sr / 1000) * c, int(opts['win'] * sr / 1000) * c
    lv = []
    while a + step <= len(d):
        s = d[a:a + step]
        lv.append(10 * math.log10(max(sum(v * v for v in s) / len(s), 1e-9) / (32767.0 * 32767.0)))
        a += step
    m = {'min': min(lv), 'max': max(lv), 'full': float(sum(1 for v in d if v >= 32767 or v <= -32768))}
    bad = 0
    for k, v in checks:
        lo, hi = v.split(':')
        ok = (lo == '' or m[k] >= float(lo)) and (hi == '' or m[k] <= float(hi))
        bad |= not ok
        print('%s %s %.2f (%s)' % ('  ok' if ok else 'FAIL', k, m[k], v))
    print('%s: %d windows of %d ms: min %.1f dBFS, max %.1f dBFS, %d clipped' % (f.split('/')[-1], len(lv),
          int(opts['win']), m['min'], m['max'], int(m['full'])))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
