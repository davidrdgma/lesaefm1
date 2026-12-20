#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""analyse_osc.py FILE.wav vibrato F0 [from=MS] [CHECK=LO:HI ...]
   analyse_osc.py FILE.wav beats F0 [from=MS] [CHECK=LO:HI ...]
   analyse_osc.py FILE.wav bright F0 [from=MS] [CHECK=LO:HI ...]
The modulation oscillator's work in a WAV of the EASEL prototype (from `from`, default 300 ms, to the end).
vibrato: the frequency period by period (interpolated upward zero crossings), in semitones from F0:
  lo, hi (semitones), rate (Hz: how often the pitch crosses its mean going up).
beats: the amplitude envelope (RMS over windows of one period of F0) of two near tones:
  rate (Hz: the envelope's strongest autocorrelation between 0.15 and 5 s, as 1 / lag), depth (dB: loudest / quietest
  envelope, 2 % trimmed).
bright: the brightness (RMS frequency on windows of ten periods of F0, hop one period):
  lo, hi (Hz), spread (hi / lo), rate (Hz: mean crossings going up).
An empty LO or HI is open. Exit 1 if a check fails."""
import sys, wave, struct, math


def load(f):
    w = wave.open(f)
    n, c, sr = w.getnframes(), w.getnchannels(), w.getframerate()
    d = struct.unpack('<%dh' % (n * c), w.readframes(n))
    return sr, list(d[0::c])


def crossings_up(series, dt):            # the mean-crossing rate of a series sampled every dt seconds
    if len(series) < 3:
        return 0.0
    mean = sum(series) / len(series)
    ups = [i for i in range(1, len(series)) if series[i - 1] < mean <= series[i]]
    return (len(ups) - 1) / ((ups[-1] - ups[0]) * dt) if len(ups) >= 2 else 0.0


def main():
    f, mode, f0 = sys.argv[1], sys.argv[2], float(sys.argv[3])
    opts, checks = {'from': 300.0}, []
    for a in sys.argv[4:]:
        k, v = a.split('=')
        (checks.append((k, v)) if ':' in v else opts.__setitem__(k, float(v)))
    sr, x = load(f)
    x = x[int(opts['from'] * sr / 1000):]
    m = {}
    if mode == 'vibrato':
        zc = [i - 1 + (-x[i - 1]) / (x[i] - x[i - 1]) for i in range(1, len(x)) if x[i - 1] < 0 <= x[i]]
        st = [12 * math.log2(sr / (b - a) / f0) for a, b in zip(zc, zc[1:])]
        sm = [sum(st[max(0, i - 2):i + 3]) / len(st[max(0, i - 2):i + 3]) for i in range(len(st))]   # 5-period average
        m['lo'], m['hi'] = min(sm), max(sm)
        t = [(a + b) / 2 / sr for a, b in zip(zc, zc[1:])]
        mean = sum(sm) / len(sm)
        ups = [t[i] for i in range(1, len(sm)) if sm[i - 1] < mean <= sm[i]]
        m['rate'] = (len(ups) - 1) / (ups[-1] - ups[0]) if len(ups) >= 2 else 0.0
    elif mode == 'beats':
        W = int(round(sr / f0))
        env = [math.sqrt(sum(v * v for v in x[i:i + W]) / W) for i in range(0, len(x) - W, W)]
        dt = W / sr
        mu = sum(env) / len(env)
        e = [v - mu for v in env]
        best, lag = -1.0, 0
        for L in range(int(0.15 / dt), min(int(5.0 / dt), len(e) // 2)):
            s = sum(e[i] * e[i + L] for i in range(len(e) - L)) / (len(e) - L)
            if s > best:
                best, lag = s, L
        m['rate'] = 1.0 / (lag * dt) if lag else 0.0
        srt = sorted(env)
        k = max(1, len(srt) // 50)
        m['depth'] = 20 * math.log10(max(srt[-k], 1e-9) / max(srt[k], 1e-9))
    else:
        P = int(round(sr / f0))
        br = []
        for i in range(P, len(x) - 10 * P, P):
            s2 = sum(v * v for v in x[i:i + 10 * P])
            d2 = sum((x[j] - x[j - 1]) ** 2 for j in range(i, i + 10 * P))
            if s2 > 0:
                br.append(sr / (2 * math.pi) * math.sqrt(d2 / s2))
        m['lo'], m['hi'] = min(br), max(br)
        m['spread'] = m['hi'] / m['lo']
        m['rate'] = crossings_up(br, P / sr)
    ok, bad = True, []
    for k, v in checks:
        lo, hi = v.split(':')
        val = m.get(k)
        if val is None or (lo != '' and val < float(lo)) or (hi != '' and val > float(hi)):
            ok = False; bad.append('%s = %s, wanted %s' % (k, 'missing' if val is None else '%.4g' % val, v))
    print('%s: %s %s %s' % (f.split('/')[-1], mode, ' '.join('%s %.4g' % (k, m[k]) for k in sorted(m)), 'ok' if ok else 'FAIL'))
    for b in bad:
        print('    ' + b)
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
