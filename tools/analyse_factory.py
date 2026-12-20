#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""analyse_factory.py DIR [--check]
FACTORY COLLECTION 01's demonstrations (DIR/NN_NAME.wav, 32): each one's length, its RMS (all of it, and where it
sounds: 50 ms windows above -60 dBFS), its peak, its DC (the mean), clipped samples (|x| >= 32767), its longest run of
silence (50 ms windows under -70 dBFS) before its last 4.5 s (a drone let go: its tail), its brightness (the RMS frequency, fs / 2pi x
rms(diff) / rms, where it sounds) and its onsets a second (rises of >= 6 dB over 20 ms). Then how far apart the presets
are: each a point (loudness, brightness, onsets, how much its loudness moves), the nearest pair. trans: how far the
macros took it (|log2| of the brightness's ratio, end to start, + the loudness's change / 6 dB; the start 0.5 .. 3 s,
the end with the macros moved: 15 .. 18 s played, the last 13 .. 6 s held or generative); under 0.25: not heard.
--check: exit 1 if one has a peak over -1 dBFS, a clip, a DC over 0.5 % of full scale, a sounding RMS outside -40 ..
-10 dBFS, a silence over 1.5 s that is not its design (EMPTY SPACE and PARTICLE: sparse, allowed 6 s), or two presets
nearer than 0.05 (their measures nearly the same). Libraries: none (the standard library)."""
import math, os, struct, sys, wave

SPARSE = ('29_', '30_')


def load(path):
    w = wave.open(path)
    n, c, sr = w.getnframes(), w.getnchannels(), w.getframerate()
    d = struct.unpack('<%dh' % (n * c), w.readframes(n))
    return sr, d[0::c]


def measure(path):
    sr, x = load(path)
    n = len(x)
    win = sr // 20
    tot2 = 0.0
    act2 = act_n = 0.0
    sil = run = 0
    db_w = []
    bright_num = bright_den = 0.0
    for i in range(0, n - win + 1, win):
        seg = x[i:i + win]
        e = sum(v * v for v in seg)
        tot2 += e
        rms = math.sqrt(e / win) / 32768.0
        db = 20 * math.log10(rms) if rms > 1e-9 else -200.0
        db_w.append(db)
        if db > -60:
            act2 += e
            act_n += win
            d2 = sum((seg[k] - seg[k - 1]) ** 2 for k in range(1, win))
            bright_num += d2
            bright_den += e
        if db < -70 and i < n - 9 * sr // 2:    # (the last 4.5 s: a drone let go, its tail by design)
            run += 1
            sil = max(sil, run)
        else:
            run = 0
    peak = max(abs(v) for v in x) / 32768.0
    clips = sum(1 for v in x if v >= 32767 or v <= -32767)
    dc = sum(x) / n / 32768.0
    on = 0
    for k in range(1, len(db_w)):
        if db_w[k] - db_w[k - 1] >= 6 and db_w[k] > -60:
            on += 1
    act_db = 10 * math.log10(act2 / act_n) - 20 * math.log10(32768) if act_n else -200.0
    bright = sr / (2 * math.pi) * math.sqrt(bright_num / bright_den) if bright_den else 0.0
    def part(a, b):                         # brightness, loudness where it sounds, seconds a .. b
        i0, i1 = int(a * sr), int(b * sr)
        num = den = 0.0
        for i in range(i0, i1 - win, win):
            seg = x[i:i + win]
            e = sum(v * v for v in seg)
            if e / win > (32768 * 1e-3) ** 2:
                den += e
                num += sum((seg[k] - seg[k - 1]) ** 2 for k in range(1, win))
        if not den:
            return 0.0, -200.0
        return sr / (2 * math.pi) * math.sqrt(num / den), 10 * math.log10(den / (i1 - i0)) - 20 * math.log10(32768)
    t = n / sr
    b0, r0 = part(0.5, 3.0)
    b1, r1 = part(15.0, 18.0) if t < 30 else part(t - 13.0, t - 6.0)   # (the macros moved: 70 % played, 80 % held)
    trans = abs(math.log2(max(b1, 1) / max(b0, 1))) + abs(r1 - r0) / 6.0
    live = [d for d in db_w if d > -60]
    mean = sum(live) / len(live) if live else 0
    spread = math.sqrt(sum((d - mean) ** 2 for d in live) / len(live)) if live else 0
    return {'sec': n / sr, 'rms': 10 * math.log10(tot2 / n + 1e-12) - 20 * math.log10(32768), 'act': act_db,
            'peak': 20 * math.log10(peak) if peak > 0 else -200, 'dc': dc, 'clips': clips, 'sil': sil * 0.05,
            'bright': bright, 'onsets': on / (n / sr), 'spread': spread, 'trans': trans}


def main():
    d = sys.argv[1]
    check = '--check' in sys.argv
    files = sorted(f for f in os.listdir(d) if f.endswith('.wav'))
    bad = 0
    res = {}
    print('%-22s %6s %7s %7s %7s %8s %5s %6s %7s %6s %6s %6s' % ('preset', 's', 'rms', 'act', 'peak', 'dc', 'clip',
                                                                   'sil', 'bright', 'on/s', 'move', 'trans'))
    for f in files:
        m = measure(os.path.join(d, f))
        res[f] = m
        why = []
        if m['peak'] > -1:
            why.append('peak')
        if m['clips']:
            why.append('clip')
        if abs(m['dc']) > 0.005:
            why.append('dc')
        if not -40 <= m['act'] <= -10:
            why.append('level')
        if m['sil'] > (6.0 if f.startswith(SPARSE) else 1.5):
            why.append('silence')
        if m['trans'] < 0.25:
            why.append('macros')
        bad += bool(why)
        print('%-22s %6.1f %7.1f %7.1f %7.1f %8.5f %5d %6.2f %7.0f %6.2f %6.1f %6.2f %s' % (
            f[:-4], m['sec'], m['rms'], m['act'], m['peak'], m['dc'], m['clips'], m['sil'], m['bright'], m['onsets'],
            m['spread'], m['trans'], ' '.join(why) or 'ok'))
    keys = list(res)
    pts = {k: (res[k]['act'] / 10.0, math.log2(max(res[k]['bright'], 20)) / 2.0, min(res[k]['onsets'], 20) / 4.0,
               res[k]['spread'] / 6.0) for k in keys}
    best = (1e9, None, None)
    for i in range(len(keys)):
        for j in range(i + 1, len(keys)):
            a, b = pts[keys[i]], pts[keys[j]]
            dist = math.sqrt(sum((p - q) ** 2 for p, q in zip(a, b)))
            if dist < best[0]:
                best = (dist, keys[i], keys[j])
    print('files %d; the nearest pair: %s, %s (%.3f)' % (len(files), best[1], best[2], best[0]))
    acts = [res[k]['act'] for k in keys]
    print('sounding RMS: %.1f .. %.1f dBFS (mean %.1f)' % (min(acts), max(acts), sum(acts) / len(acts)))
    if len(files) != 32:
        bad += 1
        print('FAIL: %d files, not 32' % len(files))
    if best[0] < 0.05:
        bad += 1
    print('ok' if not bad else '%d FAILED' % bad)
    if check and bad:
        sys.exit(1)


if __name__ == '__main__':
    main()
