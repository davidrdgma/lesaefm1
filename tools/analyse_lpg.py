#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""analyse_lpg.py FILE.wav [f0=HZ] [early=MS] [late=MS] [from=MS] [to=MS] [METRIC=LO:HI ...]
Amplitude and brightness of a WAV from the EASEL low pass gate. Envelope: RMS * sqrt(2) on windows of one period of
f0 when given (no ripple), else 5 ms; brightness:
the RMS frequency fs/(2 pi) * rms(diff x) / rms(x) on 20 ms windows (rises with the upper partials). Times in ms
from the start of the file. An empty LO or HI is open. Metrics:
  peak          the largest |sample|
  rise_ms       first note: from 10 % to 90 % of the envelope's maximum
  hold_ms       how long the envelope stays >= 97 % of its maximum (first time it gets there)
  fall_ms       after that: from 90 % down to 10 %
  db_at_500     the envelope 500 ms after the first maximum, dB re the maximum
  silent_ms     the trailing run of exact digital zeros
  onsets        notes struck: the envelope rising >= 1.5 dB over 10 ms (events >= 60 ms apart); onset_min_gap_ms and
                onset_max_gap_ms too
  bright_drop   first note: brightness at the maximum / brightness where the envelope is first 30 dB down
  bright_gain   brightness at `late` / at `early`
  click         max |x[n] - x[n-1]| / (2 pi f0 peak / fs): a sine of frequency f0 gives <= 1; a step gives more
  flat_db       envelope max - min (dB) between `from` and `to`
  lr_equal      1 if left = right
Exit 1 if a check fails."""
import sys, wave, struct, math


def load(f):
    w = wave.open(f)
    n, c, sr = w.getnframes(), w.getnchannels(), w.getframerate()
    d = struct.unpack('<%dh' % (n * c), w.readframes(n))
    return sr, list(d[0::c]), list(d[1::c] if c > 1 else d[0::c])


def main():
    f = sys.argv[1]
    opts, checks = {}, []
    for a in sys.argv[2:]:
        k, v = a.split('=')
        (checks.append((k, v)) if ':' in v else opts.__setitem__(k, float(v)))
    sr, x, r = load(f)
    W = int(round(sr / opts['f0'])) if 'f0' in opts else sr // 200   # one period of f0 (no ripple on f0), else 5 ms
    env = [math.sqrt(2.0 * sum(v * v for v in x[i:i + W]) / W) for i in range(0, len(x) - W + 1, W)]
    ms = lambda i: i * 1000.0 * W / sr                       # window index -> ms
    per10 = max(1, int(round(10.0 / ms(1))))                 # windows in ~10 ms
    m = {'peak': max(abs(v) for v in x), 'lr_equal': 1.0 if x == r else 0.0}
    emax = max(env) if env else 0.0

    def bright(t_ms):                                        # RMS frequency over 20 ms centred on t_ms
        c = int(t_ms * sr / 1000.0); a, b = max(1, c - sr // 100), min(len(x), c + sr // 100)
        s2 = sum(v * v for v in x[a:b]); d2 = sum((x[i] - x[i - 1]) ** 2 for i in range(a, b))
        return sr / (2 * math.pi) * math.sqrt(d2 / s2) if s2 > 0 else 0.0

    if emax > 0:
        i10 = next(i for i, e in enumerate(env) if e >= 0.1 * emax)
        i90 = next(i for i, e in enumerate(env) if e >= 0.9 * emax)
        imax = next(i for i, e in enumerate(env) if e >= 0.97 * emax)
        m['rise_ms'] = ms(i90 - i10)
        j = imax
        while j < len(env) and env[j] >= 0.97 * emax: j += 1
        m['hold_ms'] = ms(j - imax)
        f90 = next((i for i in range(j, len(env)) if env[i] <= 0.9 * emax), None)
        f10 = next((i for i in range(j, len(env)) if env[i] <= 0.1 * emax), None)
        if f90 is not None and f10 is not None: m['fall_ms'] = ms(f10 - f90)
        i500 = imax + int(round(500.0 / ms(1)))
        if i500 < len(env): m['db_at_500'] = 20 * math.log10(max(env[i500], 1e-9) / emax)
        k30 = next((i for i in range(imax, len(env)) if env[i] <= emax * 10 ** (-30 / 20.0)), None)
        if k30 is not None: m['bright_drop'] = bright(ms(imax) + 10) / max(bright(ms(k30)), 1e-9)
    z = 0
    while z < len(x) and x[len(x) - 1 - z] == 0: z += 1
    m['silent_ms'] = z * 1000.0 / sr
    ons, last = [], -1e9
    for i in range(per10, len(env)):
        if env[i] > 0.02 * emax and env[i] >= env[i - per10] * 10 ** (1.5 / 20.0) and ms(i) - last >= 60.0:
            ons.append(ms(i - per10)); last = ms(i)
    m['onsets'] = float(len(ons))
    m['onset_min_gap_ms'] = min((b - a for a, b in zip(ons, ons[1:])), default=0.0)
    m['onset_max_gap_ms'] = max((b - a for a, b in zip(ons, ons[1:])), default=0.0)
    if 'early' in opts and 'late' in opts:
        m['bright_early_hz'], m['bright_late_hz'] = bright(opts['early']), bright(opts['late'])
        m['bright_gain'] = m['bright_late_hz'] / max(m['bright_early_hz'], 1e-9)
    if 'f0' in opts and m['peak'] > 0:
        dmax = max(abs(x[i] - x[i - 1]) for i in range(1, len(x)))
        m['click'] = dmax / (2 * math.pi * opts['f0'] * m['peak'] / sr)
    if 'from' in opts and 'to' in opts:
        seg = env[int(opts['from'] / ms(1)):int(opts['to'] / ms(1))]
        m['flat_db'] = 20 * math.log10(max(seg) / max(min(seg), 1e-9)) if seg and max(seg) > 0 else 0.0
    ok, bad = True, []
    for k, v in checks:
        lo, hi = v.split(':')
        val = m.get(k)
        good = val is not None and (lo == '' or val >= float(lo)) and (hi == '' or val <= float(hi))
        if not good:
            ok = False; bad.append('%s = %s, wanted %s' % (k, 'missing' if val is None else '%.3f' % val, v))
    shown = ' '.join('%s %.3g' % (k, m[k]) for k, _ in checks if k in m)
    print('%s: %s | onsets at %s ms %s' % (f.split('/')[-1], shown, ','.join('%.0f' % t for t in ons[:8]), 'ok' if ok else 'FAIL'))
    for b in bad:
        print('    ' + b)
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
