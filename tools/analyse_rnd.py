#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""analyse_rnd.py FILE.wav pitch BASE_HZ DEPTH_ST [CHECK=LO:HI ...]
   analyse_rnd.py FILE.wav timbre [CHECK=LO:HI ...]
   analyse_rnd.py FILE.wav steps BASE_HZ ST,ST,.. exact|cyclic [CHECK=LO:HI ...]
   analyse_rnd.py FILE.wav levels LEVEL,LEVEL,.. [CHECK=LO:HI ...]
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
steps: the pitch plateaus (as for pitch) against semitone offsets from BASE_HZ: exact (the plateaus are that list, in
  order) or cyclic (consecutive steps of the list repeated, from any start; equal neighbours count once).
  Metrics: plateaus, match (1 if all within 0.15 %), worst_pct.
levels: the amplitude plateaus (RMS on 100 ms windows, steady within 0.1 dB for >= 150 ms), dB re the loudest,
  against the cyclic list of levels (1, 0.5, 0.25 ...). Metrics: plateaus, match (all within 0.2 dB), worst_db.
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


def find_plateaus(vals, ms_per, tol, min_ms, ratio=True):   # runs of near-equal values >= min_ms: their medians
    plateaus, run = [], []
    for v in vals + [None]:
        if v is not None and run and (abs(v / (sum(run) / len(run)) - 1) < tol if ratio else abs(v - sum(run) / len(run)) < tol):
            run.append(v)
            continue
        if len(run) * ms_per >= min_ms:
            plateaus.append(sorted(run)[len(run) // 2])
        run = [v] if v is not None else []
    return plateaus


def pitch_plateaus(x, sr):
    W, H = int(0.04 * sr), int(0.01 * sr)
    fs = [freq(x[i:i + W], sr) for i in range(0, len(x) - W, H)]
    return [p for seg in split_pos(fs) for p in find_plateaus(seg, 10, 0.002, 100)]   # silence cuts a plateau


def split_pos(fs):                      # the runs of measurable windows (silence cuts them)
    seg, out = [], []
    for f in fs:
        if f > 0:
            seg.append(f)
        elif seg:
            out.append(seg); seg = []
    if seg:
        out.append(seg)
    return out


def steps(x, sr, base, sts, mode):
    plateaus = pitch_plateaus(x, sr)
    merged = []                          # neighbours with the same value are one plateau
    for p in plateaus:
        if not merged or abs(p / merged[-1] - 1) > 0.002:
            merged.append(p)
    plateaus = merged
    want = [base * 2 ** (s / 12.0) for s in sts]
    if mode == 'cyclic':
        seq = []
        for k in range(len(want) * (len(plateaus) + 2)):
            w = want[k % len(want)]
            if not seq or abs(w / seq[-1] - 1) > 1e-9:
                seq.append(w)
        starts = range(len(want))
    else:
        seq, starts = want, [0]
    best = 1.0
    for j in starts:
        if j + len(plateaus) > len(seq) or (mode != 'cyclic' and len(plateaus) != len(seq)):
            continue
        best = min(best, max((abs(p / seq[j + i] - 1) for i, p in enumerate(plateaus)), default=1.0))
    m = {'plateaus': float(len(plateaus)), 'worst_pct': best * 100, 'match': 1.0 if plateaus and best < 0.0015 else 0.0}
    return m, ' '.join('%.1f' % p for p in plateaus[:14])


def levels(x, sr, lv):
    W, H = int(0.1 * sr), int(0.01 * sr)          # 100 ms: many periods, little ripple (40 ms gave +-0.1 dB at 220 Hz)
    db = [10 * math.log10(max(sum(v * v for v in x[i:i + W]) / W, 1e-9)) for i in range(0, len(x) - W, H)]
    pl = find_plateaus(db, 10, 0.1, 150, ratio=False)
    top = max(pl) if pl else 0.0
    pl = [p - top for p in pl]
    want = [20 * math.log10(v) for v in lv]
    best = 99.0
    for j in range(len(want)):
        best = min(best, max((abs(p - want[(j + i) % len(want)]) for i, p in enumerate(pl)), default=99.0))
    m = {'plateaus': float(len(pl)), 'worst_db': best, 'match': 1.0 if pl and best < 0.2 else 0.0}
    return m, ' '.join('%.2f' % p for p in pl[:14])


def pitch(x, sr, base, depth):
    plateaus = pitch_plateaus(x, sr)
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
    elif mode == 'steps':
        m, shown = steps(x, sr, float(sys.argv[3]), [float(s) for s in sys.argv[4].split(',')], sys.argv[5])
        checks = sys.argv[6:]
    elif mode == 'levels':
        m, shown = levels(x, sr, [float(s) for s in sys.argv[3].split(',')])
        checks = sys.argv[4:]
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
    unit = {'pitch': 'Hz', 'steps': 'Hz', 'levels': 'dB'}.get(mode, 'Hz (brightness, 50 ms)')
    print('%s: %s %s | %s %s' % (f.split('/')[-1], mode, ' '.join('%s %.4g' % (k, m[k]) for k in sorted(m)), unit, shown))
    print('    ' + ('ok' if ok else 'FAIL'))
    for b in bad:
        print('    ' + b)
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
