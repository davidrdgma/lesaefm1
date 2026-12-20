#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Writes app/tests/easel_factory_demo.txt: FACTORY COLLECTION 01's 32 demonstrations, one WAV each in
app/build/host/factory/ (NN_NAME.wav), from the simulator's engine as it is (no processing). Each preset from a fresh
power-on (reboot), loaded by PRESET from INIT; then by its kind:
  play  played (about 19 s): a phrase (velocities, lengths, a pressure); each macro swept over seven notes (K1 TIMBRE,
        K2 MOTION, K3 RANDOM, K4 SPACE to 70 %, kept), a phrase after each, a last note into its tail
  drone held by PLAY (the drone) on a note of its register (about 45 s): 8 s as it is, each macro swept to 80 % over
        6 s and left 2 s, the drone let go, the tail
  gen   playing by itself (about 45 s): 12 s as it is, then the macros as a drone's
COLLAPSE: as a drone, the macros to 100 %.
Usage: gen_factory_demo.py OUT.txt"""
import sys

NAMES = ["ELECTRICWOOD", "SILVER PLUCK", "VOLTAGE DNA", "VOLT RITUAL", "BROKENBRONZE", "GLASS TEMPLE", "COLD ALLOY",
         "FRACT BELLS", "BLACK MONO", "SUBTERRANEAN", "DEAD SIGNAL", "EVENTHORIZON", "BREATHING", "MYCELIUM",
         "LIVING CIRC", "TECTONIC", "MICROFRACT", "BROKEN LOGIC", "SYNTH INSECT", "ASYMMETRIC", "AUTONOMOUS",
         "ATTRACTOR", "EMERGENT", "NEVERREPEAT", "POWER STRUCT", "INDUST DECAY", "VOLT ABUSE", "COLLAPSE", "PARTICLE",
         "EMPTY SPACE", "SINE RITUAL", "LESS IS MORE"]
# kind, and for drones: the octave (OCT steps) and the key held (0 F .. 26 G, 4 A, 7 C, 9 D, 11 E)
KIND = {1: ('play',), 2: ('play',), 3: ('play',), 4: ('gen',), 5: ('play',), 6: ('play',), 7: ('play',),
        8: ('gen',), 9: ('drone', -2, 4), 10: ('drone', -2, 9), 11: ('drone', -1, 7), 12: ('drone', -2, 11),
        13: ('drone', -1, 4), 14: ('drone', -1, 9), 15: ('gen',), 16: ('drone', -2, 4), 17: ('gen',), 18: ('gen',),
        19: ('gen',), 20: ('gen',), 21: ('gen',), 22: ('gen',), 23: ('gen',), 24: ('gen',), 25: ('play',),
        26: ('drone', -1, 7), 27: ('drone', -1, 4), 28: ('drone', -1, 4), 29: ('gen',), 30: ('gen',),
        31: ('play',), 32: ('play',)}
PRESSURE = {2, 7, 25, 32}        # presets the hands' pressure plays: their phrases press
PHRASE = [(7, 100, 300, 80), (11, 70, 200, 60), (14, 115, 450, 90), (16, 50, 200, 50), (14, 90, 250, 60),
          (9, 120, 500, 120)]        # key, velocity, held ms, then ms


def fname(n):
    return 'factory/%02d_%s.wav' % (n, NAMES[n - 1].replace(' ', '_'))


def phrase(n, out):
    for k, v, held, gap in PHRASE:
        p = 70 if n in PRESSURE and held >= 300 else 0
        out.append('key %d down %d %d' % (k, v, p) if p else 'key %d down %d' % (k, v))
        out.append('wait %d' % held)
        out.append('key %d up' % k)
        out.append('wait %d' % gap)


def swept(knob, amount, out):
    """the macro moved amount % over seven notes (a tenth at each, 100 ms apart)"""
    keys = [7, 11, 14, 19, 14, 11, 7]
    for i, k in enumerate(keys):
        out.append('spin %s %d' % (knob, amount // 7 + (1 if i < amount % 7 else 0)))
        out.append('key %d down %d' % (k, 90 + 5 * (i % 3)))
        out.append('wait 120')
        out.append('key %d up' % k)
        out.append('wait 80')


def sweep_slow(knob, amount, ms, out):
    """the macro moved amount % over ms, a detent at a time"""
    gap = ms // amount
    for _ in range(amount):
        out.append('spin %s 1' % knob)
        out.append('wait %d' % (gap - 1))


def demo(n, out):
    kind = KIND[n]
    out += ['', '# %02d %s (%s)' % (n, NAMES[n - 1], kind[0]), 'reboot', 'wait 600', 'spin PRESET %d' % n,
            'wait 1700', 'expect pr_kind 1', 'expect pr_num %d' % n, 'expect page 13']
    if kind[0] == 'play':
        out.append('wav %s' % fname(n))
        phrase(n, out)
        for knob in ('K1', 'K2', 'K3', 'K4'):
            swept(knob, 70, out)
            phrase(n, out)
        out += ['key 7 down 100', 'wait 800', 'key 7 up', 'wait 2500', 'wavstop', 'expect fc_finite 1']
        return
    top = 100 if n == 28 else 80
    if kind[0] == 'drone':
        oct_, key = kind[1], kind[2]
        out += ['tap OCT-'] * (-oct_)
        out += ['key %d down 100' % key, 'press PLAY', 'wav %s' % fname(n), 'wait 650', 'release PLAY', 'wait 30',
                'key %d up' % key, 'expect drone 1']
        if n == 16:                    # TECTONIC: other notes held a while: the masses glide (3 s)
            out += ['wait 2000', 'key %d down 100' % (key + 5), 'wait 3000', 'key %d up' % (key + 5), 'wait 2300']
        else:
            out.append('wait 7300')
    else:
        out += ['wav %s' % fname(n), 'wait 12000']
    for knob in ('K1', 'K2', 'K3', 'K4'):
        sweep_slow(knob, top, 6000, out)
        out.append('wait 2000')
    out.append('expect fc_finite 1')
    if kind[0] == 'drone':
        out += ['press PLAY', 'wait 650', 'release PLAY', 'wait 30', 'expect drone 0', 'wait 4000']
    else:
        out.append('wait 1000')
    out += ['wavstop', 'expect fc_finite 1']


def main():
    out = ['# EASEL FM1: FACTORY COLLECTION 01, its 32 demonstrations (tools/gen_factory_demo.py writes this file).',
           '# Each preset from a power-on, loaded by PRESET; its WAV in factory/ (tools/analyse_factory.py measures them).',
           'factory collection']
    for n in range(1, 33):
        demo(n, out)
    out += ['', 'expect store_writes 0', 'expect kdrop 0', 'expect ev_dropped 0']
    open(sys.argv[1], 'w').write('\n'.join(out) + '\n')


if __name__ == '__main__':
    main()
