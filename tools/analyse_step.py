#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""A discontinuity at a change of sound, whatever the timbre:
python3 analyse_step.py FILE.wav at=MS,MS,... [ratio=LO:HI] [span_ms=LO:HI]

For each time (ms from the file's start) it takes the largest step between two samples |x[n] - x[n-1]| in three
windows: BEFORE (t-150 .. t-20 ms), DURING (t-20 .. t+200 ms: the change) and AFTER (t+300 .. t+450 ms: the new sound
settled). A click is a step the sounds on either side do not have: DURING above both. ratio = DURING / max(BEFORE,
AFTER): about 1 for a change of timbre (its steps those of the louder or brighter of the two sounds), well above 1 for
a click. (analyse_lpg.py's click compares the steps with a sine's: right for a sine, not for a folded or modulated
tone, whose own steps are steeper.) Both channels; the largest.
span_ms: where DURING's steps above max(BEFORE, AFTER) lie, first to last (ms; 0: none): a click is a few samples
within a millisecond; a morph's way through sounds brighter than either end (a deep change gliding back) spreads
over tens of ms. Checked only when given. Exit 1 when a ratio or a span is out of its bounds."""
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


def span_over(chans, a, b, level, sr):    # first .. last sample in a..b whose step exceeds level: ms
    idx = [i for c in chans for i in range(max(1, a), min(len(c), b)) if abs(c[i] - c[i - 1]) > level]
    return (max(idx) - min(idx) + 1) * 1000.0 / sr if idx else 0.0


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
    slo, shi = (float(v) if v else None for v in opts['span_ms'].split(':')) if 'span_ms' in opts else (None, None)
    ms = lambda t: int(t * sr / 1000)
    ok, out = True, []
    for t in (float(x) for x in opts['at'].split(',')):
        b = max(biggest_step(c, ms(t - 150), ms(t - 20)) for c in chans)
        d = max(biggest_step(c, ms(t - 20), ms(t + 200)) for c in chans)
        a = max(biggest_step(c, ms(t + 300), ms(t + 450)) for c in chans)
        r = d / max(b, a, 1)
        sp = span_over(chans, ms(t - 20), ms(t + 200), max(b, a), sr)
        good = (lo is None or r >= lo) and (hi is None or r <= hi) and \
               (r <= 1.0 or 'span_ms' not in opts or ((slo is None or sp >= slo) and (shi is None or sp <= shi)))
        ok &= good
        out.append('%g ms: %d / max(%d, %d) = %.3f, span %.1f ms%s' % (t, d, b, a, r, sp, '' if good else ' FAIL'))
    print('%s: %s %s' % (path.split('/')[-1], ' | '.join(out), 'ok' if ok else 'FAIL'))
    sys.exit(0 if ok else 1)


main()
