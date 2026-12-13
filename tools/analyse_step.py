#!/usr/bin/env python3
"""A discontinuity at a change of sound, whatever the timbre: python3 analyse_step.py FILE.wav at=MS,MS,... [ratio=LO:HI]

For each time (ms from the file's start) it takes the largest step between two samples |x[n] - x[n-1]| in three
windows: BEFORE (t-150 .. t-20 ms), DURING (t-20 .. t+200 ms: the change) and AFTER (t+300 .. t+450 ms: the new sound
settled). A click is a step the sounds on either side do not have: DURING above both. ratio = DURING / max(BEFORE,
AFTER): about 1 for a change of timbre (its steps those of the louder or brighter of the two sounds), well above 1 for
a click. (analyse_lpg.py's click compares the steps with a sine's: right for a sine, not for a folded or modulated
tone, whose own steps are steeper.) Both channels; the largest. Exit 1 when a ratio is out of its bounds."""
import struct
import sys
import wave


def load(path):
    w = wave.open(path, 'rb')
    ch, sw, sr, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
    raw = w.readframes(n)
    if sw != 2:
        raise SystemExit('16-bit WAV only')
    v = struct.unpack('<%dh' % (n * ch), raw)
    return [v[c::ch] for c in range(ch)], sr


def biggest_step(x, a, b):
    a, b = max(1, a), min(len(x), b)
    m = 0
    for i in range(a, b):
        d = abs(x[i] - x[i - 1])
        if d > m:
            m = d
    return m


def main():
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    path, opts = sys.argv[1], dict(a.split('=', 1) for a in sys.argv[2:])
    chans, sr = load(path)
    lo, hi = (float(v) if v else None for v in opts.get('ratio', ':1.15').split(':'))
    ms = lambda t: int(t * sr / 1000)
    ok, out = True, []
    for t in (float(x) for x in opts['at'].split(',')):
        b = max(biggest_step(c, ms(t - 150), ms(t - 20)) for c in chans)
        d = max(biggest_step(c, ms(t - 20), ms(t + 200)) for c in chans)
        a = max(biggest_step(c, ms(t + 300), ms(t + 450)) for c in chans)
        r = d / max(b, a, 1)
        good = (lo is None or r >= lo) and (hi is None or r <= hi)
        ok &= good
        out.append('%g ms: %d / max(%d, %d) = %.3f%s' % (t, d, b, a, r, '' if good else ' FAIL'))
    print('%s: %s %s' % (path.split('/')[-1], ' | '.join(out), 'ok' if ok else 'FAIL'))
    sys.exit(0 if ok else 1)


main()
