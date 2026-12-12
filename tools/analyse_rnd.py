#!/usr/bin/env python3
"""analyse_rnd.py FILE.wav pitch BASE_HZ DEPTH_ST [CHECK=LO:HI ...]
   analyse_rnd.py FILE.wav timbre [CHECK=LO:HI ...]
The Source of Uncertainty in a WAV of the EASEL prototype.
pitch: the pitch steps (held random value 0 -> +-DEPTH semitones around BASE_HZ) against a replica of the app's
  generator (core/easel_random: xorshift32 13/17/5, seed RND_SEED of app/app.c, four draws a trigger, value 0 the first,
  24 bits): the measured plateaus (40 ms windows, interpolated zero crossings, steady within 0.2 % for >= 100 ms) must be
  consecutive values of that sequence (the offset is searched: the triggers before the recording are not counted).
  Metrics: plateaus, match (1 if every plateau is its value within 0.15 %), offset (the draw the first plateau is),
  worst_pct (the worst plateau's error, %), spread_st (highest - lowest plateau, semitones).
timbre: brightness (the RMS frequency on 5 ms windows) of a steady pitch whose timbre moves.
  Metrics: spread (brightest / dullest, 50 ms averages), step (the largest ratio between neighbouring 5 ms windows: a
  smoothed change stays near 1, a jump does not).
An empty LO or HI is open. Exit 1 if a check fails."""
import sys, wave, struct, math

SEED = 0x2081EA5E


def load(f):
    w = wave.open(f)
    n, c, sr = w.getnframes(), w.getnchannels(), w.getframerate()
    d = struct.unpack('<%dh' % (n * c), w.readframes(n))
    return sr, list(d[0::c])


def replica(count):                      # value 0 of each of `count` triggers
    x, out = SEED, []
    for _ in range(count):
        vals = []
        for _k in range(4):
            x ^= (x << 13) & 0xFFFFFFFF
            x ^= x >> 17
            x ^= (x << 5) & 0xFFFFFFFF
            vals.append((x >> 8) / 16777216.0)
        out.append(vals[0])
    return out


def freq(s, sr):                         # interpolated upward zero crossings
    xs = [i - 1 + (-s[i - 1]) / (s[i] - s[i - 1]) for i in range(1, len(s)) if s[i - 1] < 0 <= s[i]]
    return (len(xs) - 1) * sr / (xs[-1] - xs[0]) if len(xs) >= 3 else 0.0


def pitch(x, sr, base, depth):
    W, H = int(0.04 * sr), int(0.01 * sr)
    fs = [freq(x[i:i + W], sr) for i in range(0, len(x) - W, H)]
    plateaus, run = [], []
    for v in fs + [0.0]:
        if v > 0 and run and abs(v / (sum(run) / len(run)) - 1) < 0.002:
            run.append(v)
            continue
        if len(run) * 10 >= 100:
            plateaus.append(sorted(run)[len(run) // 2])
        run = [v] if v > 0 else []
    exp = [base * 2 ** (depth * (2 * v - 1) / 12.0) for v in replica(6000)]
    best = None
    for j in range(len(exp) - len(plateaus)):
        err = max((abs(p / exp[j + i] - 1) for i, p in enumerate(plateaus)), default=1.0)
        if best is None or err < best[1]:
            best = (j, err)
    m = {'plateaus': float(len(plateaus)), 'offset': float(best[0]) if best else -1.0,
         'worst_pct': best[1] * 100 if best else 100.0}
    m['match'] = 1.0 if plateaus and best and best[1] < 0.0015 else 0.0
    m['spread_st'] = 12 * math.log2(max(plateaus) / min(plateaus)) if plateaus else 0.0
    return m, ' '.join('%.1f' % p for p in plateaus[:12])


def timbre(x, sr):
    W = sr // 200
    br = []
    for i in range(W, len(x) - W, W):
        s2 = sum(v * v for v in x[i:i + W])
        d2 = sum((x[k] - x[k - 1]) ** 2 for k in range(i, i + W))
        br.append(sr / (2 * math.pi) * math.sqrt(d2 / s2) if s2 > 0 else 0.0)
    br = [b for b in br[20:] if b > 0]               # skip the first 100 ms
    avg = [sum(br[i:i + 10]) / 10 for i in range(0, len(br) - 10, 10)]
    m = {'spread': max(avg) / min(avg) if avg else 0.0,
         'step': max((max(a, b) / min(a, b) for a, b in zip(br, br[1:])), default=0.0)}
    return m, ' '.join('%.0f' % a for a in avg[:12])


def main():
    f, mode = sys.argv[1], sys.argv[2]
    sr, x = load(f)
    if mode == 'pitch':
        m, shown = pitch(x, sr, float(sys.argv[3]), float(sys.argv[4]))
        checks = sys.argv[5:]
    else:
        m, shown = timbre(x, sr)
        checks = sys.argv[3:]
    ok, bad = True, []
    for c in checks:
        k, v = c.split('=')
        lo, hi = v.split(':')
        val = m.get(k)
        if val is None or (lo != '' and val < float(lo)) or (hi != '' and val > float(hi)):
            ok = False; bad.append('%s = %s, wanted %s' % (k, 'missing' if val is None else '%.4g' % val, v))
    print('%s: %s %s | %s %s' % (f.split('/')[-1], mode, ' '.join('%s %.4g' % (k, m[k]) for k in sorted(m)),
                                 'Hz' if mode == 'pitch' else 'Hz (brightness, 50 ms)', shown))
    print('    ' + ('ok' if ok else 'FAIL'))
    for b in bad:
        print('    ' + b)
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
