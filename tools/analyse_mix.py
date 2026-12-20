#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""analyse_mix.py FILE.wav [from=MS] [to=MS] [CHECK=LO:HI ...]
Levels in a steady stretch of a WAV of the EASEL mixer (default 150..550 ms), dBFS (a full-scale sine = 0 dBFS):
  aF        the component at F Hz (Hann-windowed DFT evaluated at F: no scalloping), e.g. a220, a330
  dF_G      aF - aG, dB (e.g. d220_330: channel 1 against channel 2)
  others    the strongest component on the 55 Hz grid up to 5 kHz other than the aF asked for (spill, distortion)
  peak      the largest |sample| of the whole file, dBFS;  full  the samples at +-32767 / -32768 (clipping)
  lr        1 if left = right
An empty LO or HI is open. Exit 1 if a check fails."""
import sys, wave, struct, math, cmath


def main():
    f = sys.argv[1]
    opts, checks = {'from': 150.0, 'to': 550.0}, []
    for a in sys.argv[2:]:
        k, v = a.split('=')
        (checks.append((k, v)) if ':' in v else opts.__setitem__(k, float(v)))
    w = wave.open(f)
    n, c, sr = w.getnframes(), w.getnchannels(), w.getframerate()
    d = struct.unpack('<%dh' % (n * c), w.readframes(n))
    x, r = list(d[0::c]), list(d[1::c] if c > 1 else d[0::c])
    s = x[int(opts['from'] * sr / 1000):int(opts['to'] * sr / 1000)]
    win = [0.5 - 0.5 * math.cos(2 * math.pi * i / (len(s) - 1)) for i in range(len(s))]
    ws = [a * b for a, b in zip(s, win)]
    norm = 2.0 / sum(win) / 32767.0

    def level(fr):
        z, p, acc = cmath.exp(-2j * math.pi * fr / sr), 1 + 0j, 0j
        for v in ws:
            acc += v * p
            p *= z
        return 20 * math.log10(max(abs(acc) * norm, 1e-12))

    m = {'peak': 20 * math.log10(max(max(abs(v) for v in x), 1e-9) / 32767.0),
         'full': float(sum(1 for v in x if v >= 32767 or v <= -32768)), 'lr': 1.0 if x == r else 0.0}
    asked = set()
    for k, _ in checks:
        if k[0] == 'a' and k[1:].replace('.', '').isdigit():
            asked.add(float(k[1:]))
        if k[0] == 'd' and '_' in k:
            asked.update(float(t) for t in k[1:].split('_'))
    for fr in asked:
        m['a%g' % fr] = level(fr)
    for k, _ in checks:
        if k[0] == 'd' and '_' in k:
            p, q = k[1:].split('_')
            m[k] = m['a%g' % float(p)] - m['a%g' % float(q)]
    if any(k == 'others' for k, _ in checks):
        m['others'] = max(level(55.0 * i) for i in range(1, 91) if all(abs(55.0 * i - a) > 1 for a in asked))
    ok, bad = True, []
    for k, v in checks:
        lo, hi = v.split(':')
        val = m.get(k)
        good = val is not None and (lo == '' or val >= float(lo)) and (hi == '' or val <= float(hi))
        if not good:
            ok = False; bad.append('%s = %s, wanted %s' % (k, 'missing' if val is None else '%.2f' % val, v))
    print('%s: %s %s' % (f.split('/')[-1], ' '.join('%s %.2f' % (k, m[k]) for k, _ in checks if k in m), 'ok' if ok else 'FAIL'))
    for b in bad:
        print('    ' + b)
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
