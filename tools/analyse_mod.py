#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""analyse_mod.py FILE.wav F0 [wave=sine|tri|saw|pulse] [pw=0..1] [ratio=R] [pm=TURNS] [fold=0..1] [am=0..1]
Checks a steady note of the EASEL complex oscillator against a model of core/easel_cx (sine or triangle carrier, PM by
a sine modulator at R * F0, smooth fold, unipolar AM, clip), on the partials of F0 / L (L: the smallest number of carrier
periods holding whole modulator periods). The only free value is the modulator's phase (the oscillators run free): it
is fitted. Pass: every partial the model puts above -40 dB (re the strongest) within 1 dB; partials the model puts below
-60 dB measured below -60 dB, between -60 and -40 below -34 dB; nothing between the partials above -40 dB (the pitch);
left = right; peak > 100 and no clipping. Skips the first 150 ms (ramps, attack); analyses 0.4 s. Pure Python."""
import sys, wave, struct, math, cmath
from fractions import Fraction

FS_CORE = 44100.0                       # the rate app.c gives easel_cx_init (its bandwidth caps use it)
SPP = 256                               # model samples per carrier period
NH = 16                                 # carrier harmonics compared


def load(f):
    w = wave.open(f)
    n, c, sr = w.getnframes(), w.getnchannels(), w.getframerate()
    d = struct.unpack('<%dh' % (n * c), w.readframes(n))
    return sr, d[0::c], (d[1::c] if c > 1 else d[0::c])


def wave_fn(name, pw=0.5):              # core/easel_wave easel_wave_naive
    if name == 'sine':
        return lambda q: math.sin(2.0 * math.pi * q)
    if name == 'saw':
        return lambda q: 2.0 * q - 1.0
    if name == 'pulse':
        dc = 2.0 * pw - 1.0
        sc = 1.0 / (1.0 + abs(dc))
        return lambda q: ((1.0 if q < pw else -1.0) - dc) * sc
    return lambda q: 4.0 * q if q < 0.25 else (2.0 - 4.0 * q if q < 0.75 else 4.0 * q - 4.0)   # triangle


def measure(s, sr, freqs):
    """Hann-windowed DFT magnitudes at the given frequencies (no scalloping: evaluated at the frequency itself)."""
    m = len(s)
    ws = [x * (0.5 - 0.5 * math.cos(2.0 * math.pi * i / (m - 1))) for i, x in enumerate(s)]
    out = []
    for f in freqs:
        z, p, acc = cmath.exp(-2j * math.pi * f / sr), 1 + 0j, 0j
        for x in ws:
            acc += x * p
            p *= z
        out.append(abs(acc))
    return out


def model(f0, wv, ratio, pm, fold, am, L, psi, kmax):
    """|DFT| of the model over L carrier periods, bins 1..kmax (bin k = k * f0 / L)."""
    n_tot = L * SPP
    idx = pm
    if pm > 0.0:                                         # easel_cx.c: Carson cap with fm_bw = 0.30
        bmax = max((0.30 * FS_CORE - f0) / (f0 * ratio) - 1.0, 0.0)
        idx = min(pm, bmax / (2.0 * math.pi))
    cap = min(max(0.30 * FS_CORE / f0 - 1.0, 0.0), 8.0 * math.pi)   # smooth-fold drive cap with fold_bw = 0.30
    beta = cap * fold
    w = min(2.0 * beta / math.pi, 1.0)
    y = []
    for n in range(n_tot):
        ph = n / SPP                                     # carrier phase, turns
        m = math.sin(2.0 * math.pi * ratio * ph + psi)
        q = (ph + idx * m) % 1.0
        x = wv(q)
        if beta > 0.0:
            x = x + w * (math.sin(beta * x) - x)
        x *= 1.0 - 0.5 * am * (1.0 - m)
        y.append(max(-1.0, min(1.0, x)))
    tw = [cmath.exp(-2j * math.pi * i / n_tot) for i in range(n_tot)]
    return [abs(sum(y[n] * tw[(k * n) % n_tot] for n in range(n_tot))) for k in range(1, kmax + 1)]


def db(v, ref):
    return 20.0 * math.log10(max(v, 1e-12) / ref)


def main():
    f, f0 = sys.argv[1], float(sys.argv[2])
    a = dict(x.split('=') for x in sys.argv[3:])
    wv_name = a.get('wave', 'sine')
    ratio, pm, fold, am = (float(a.get(k, d)) for k, d in (('ratio', 1), ('pm', 0), ('fold', 0), ('am', 0)))
    L = Fraction(ratio).limit_denominator(64).denominator
    kmax = NH * L
    sr, left, right = load(f)
    ok = True
    why = []
    if list(left) != list(right):
        ok = False; why.append('L != R')
    s = left[int(0.15 * sr):int(0.15 * sr) + int(0.4 * sr)]
    pk = max(abs(x) for x in s)
    if not (100 < pk < 32700):
        ok = False; why.append('peak %d' % pk)
    fb = f0 / L
    meas = measure(s, sr, [k * fb for k in range(1, kmax + 1)])
    between = measure(s, sr, [(k + 0.5) * fb for k in range(0, kmax)])
    mref = max(meas)
    mdb = [db(v, mref) for v in meas]
    wv = wave_fn(wv_name, float(a.get('pw', 0.5)))
    modulated = pm > 0.0 or am > 0.0

    def fit(psi):
        md = model(f0, wv, ratio, pm, fold, am, L, psi, kmax)
        r = max(md)
        d = [db(v, r) for v in md]
        return sum((max(x, -60.0) - max(y, -60.0)) ** 2 for x, y in zip(d, mdb) if max(x, y) > -50.0), d

    if modulated:                                        # the modulator's phase: a grid, then a golden search
        best = min((fit(2 * math.pi * i / 72)[0], 2 * math.pi * i / 72) for i in range(72))[1]
        lo, hi = best - math.pi / 36, best + math.pi / 36
        g = (math.sqrt(5) - 1) / 2
        for _ in range(18):
            c1, c2 = hi - g * (hi - lo), lo + g * (hi - lo)
            if fit(c1)[0] < fit(c2)[0]:
                hi = c2
            else:
                lo = c1
        psi = (lo + hi) / 2
    else:
        psi = 0.0
    _, ddb = fit(psi)
    worst = 0.0
    for k, (x, y) in enumerate(zip(ddb, mdb), 1):
        if x >= -40.0:
            worst = max(worst, abs(x - y))
            if abs(x - y) > 1.0:
                ok = False; why.append('bin %d: model %.1f dB, measured %.1f dB' % (k, x, y))
        elif y > (-60.0 if x < -60.0 else -34.0):
            ok = False; why.append('bin %d: model %.1f dB, measured %.1f dB' % (k, x, y))
    bmax = max(db(v, mref) for v in between)
    if bmax > -40.0:
        ok = False; why.append('between partials %.1f dB' % bmax)
    strong = sum(1 for x in ddb if x >= -40.0)
    show = ' '.join('%d:%.1f' % (k, y) for k, y in enumerate(mdb, 1) if y >= -40.0)[:150]
    print('%s: %s r=%g pm=%g fold=%g am=%g | %d partials > -40 dB, worst error %.2f dB, between %.1f dB, peak %d %s'
          % (f.split('/')[-1], wv_name, ratio, pm, fold, am, strong, worst, bmax, pk, 'ok' if ok else 'FAIL'))
    print('    measured (bin:dB, bin k = k * %.3f Hz): %s' % (fb, show))
    for w in why[:6]:
        print('    ' + w)
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
