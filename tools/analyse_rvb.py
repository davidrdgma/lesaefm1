#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""analyse_rvb.py FILE.wav from=MS [CHECK=LO:HI ...]
The reverb's tail in a WAV of the EASEL prototype, from `from` (ms: after the dry sound has stopped) to the end.
  tail_db   the RMS of the 200 ms from `from`, dB re the file's loudest 100 ms (the tail is there, or not)
  rt60      seconds: the Schroeder integral of the tail, its slope fitted from -5 to -25 dB
  bright    Hz: the RMS frequency (fs / 2 pi * rms(diff) / rms) of the 200 ms from `from`
  peak      dBFS of the whole file;  full  samples at +-32767 / -32768
  lr        1 if left = right
An empty LO or HI is open. Exit 1 if a check fails."""
import sys, wave, struct, math


def main():
    f = sys.argv[1]
    opts, checks = {}, []
    for a in sys.argv[2:]:
        k, v = a.split('=')
        (checks.append((k, v)) if ':' in v else opts.__setitem__(k, float(v)))
    w = wave.open(f)
    n, c, sr = w.getnframes(), w.getnchannels(), w.getframerate()
    d = struct.unpack('<%dh' % (n * c), w.readframes(n))
    x, r = list(d[0::c]), list(d[1::c] if c > 1 else d[0::c])
    a = int(opts.get('from', 0) * sr / 1000)
    W = sr // 10
    loud = max((sum(v * v for v in x[i:i + W]) / W for i in range(0, max(1, len(x) - W), W // 2)), default=1e-12)
    seg = x[a:a + sr // 5]
    e = sum(v * v for v in seg) / max(1, len(seg))
    m = {'tail_db': 10 * math.log10(max(e, 1e-12) / max(loud, 1e-12)),
         'peak': 20 * math.log10(max(max(abs(v) for v in x), 1e-9) / 32767.0),
         'full': float(sum(1 for v in x if v >= 32767 or v <= -32768)), 'lr': 1.0 if x == r else 0.0}
    d2 = sum((seg[i] - seg[i - 1]) ** 2 for i in range(1, len(seg)))
    m['bright'] = sr / (2 * math.pi) * math.sqrt(d2 / (e * len(seg))) if e > 0 else 0.0
    tail = x[a:]
    edc, acc = [0.0] * len(tail), 0.0
    for i in range(len(tail) - 1, -1, -1):
        acc += tail[i] * tail[i]
        edc[i] = acc
    t5 = t25 = None
    for i, v in enumerate(edc):
        db = 10 * math.log10(v / edc[0] + 1e-30) if edc and edc[0] > 0 else -999
        if t5 is None and db <= -5:
            t5 = i
        if db <= -25:
            t25 = i
            break
    m['rt60'] = 3.0 * (t25 - t5) / sr if t5 is not None and t25 is not None and t25 > t5 else 0.0
    ok, bad = True, []
    for k, v in checks:
        lo, hi = v.split(':')
        val = m.get(k)
        if val is None or (lo != '' and val < float(lo)) or (hi != '' and val > float(hi)):
            ok = False; bad.append('%s = %s, wanted %s' % (k, 'missing' if val is None else '%.3f' % val, v))
    print('%s: %s %s' % (f.split('/')[-1], ' '.join('%s %.3g' % (k, m[k]) for k, _ in checks if k in m), 'ok' if ok else 'FAIL'))
    for b in bad:
        print('    ' + b)
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
