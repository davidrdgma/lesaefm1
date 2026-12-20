# LESAEFM1

**An open-source West Coast synthesis firmware.**

*Immediacy in playing. Depth in sound. Freedom to experiment.*

LESAEFM1 turns the M-VAVE FM1 (FM-1) into a monophonic West Coast synthesizer: a complex oscillator shaped by
wavefolding, FM and AM, voiced through low pass gates, moved by a pulser, a source of uncertainty and sequencers, and
patched through a virtual patch field. Every control does one thing, close to the hand; the depth is in the sound.

> **Beta.** LESAEFM1 is under active development and tested on a small number of units. Keep M-VAVE's own firmware at
> hand to go back to (below), and report what you find (`docs/TESTER_GUIDE.md`).

> **Independent project.** LESAEFM1 is not an official product and is not affiliated with, endorsed by or sponsored
> by M-VAVE or by the makers of the historical instruments it studies. It is not a reproduction of any commercial
> instrument. Trademarks belong to their owners (`NOTICE`).

## What it has

- **Complex oscillator**: a main oscillator (sine, triangle, saw, pulse), a modulation oscillator tracking the keys
  or free, phase modulation, amplitude modulation and wavefolding (TIMBRE).
- **Envelope** (attack, sustain, decay; sustained or transient) and **dual low pass gates** with vactrol-like response.
- **Pulser** (one-shot, cycling, clock-synced) and **Source of Uncertainty** (four random voltages).
- **Voltage Sequencer**: five stages with values, pulses, length and advance modes.
- **Pattern Sequencer**: LIVE and STEP recording, up to 64 steps and 64 notes, a bank of 64 numbered patterns, a
  pattern can follow a preset.
- **Arpeggiator** and a **master clock** (internal tempo or MIDI clock), each engine free or on the clock.
- **Virtual Patch Field**: a 16-cord modulation matrix, with **RANDOM PATCH** (five profiles: generate, mutate,
  evolve, restore).
- **EXPERIMENT**: snapshot, recall, MUTATE (variations of the sound), FREEZE.
- **Four macros** per preset, a **spring reverb**, keyboard velocity and pressure, portamento and glide.
- **Presets**: **Factory Collection 01** (32 sounds, read-only) and 64 user slots, with SAVE, SAVE AS, RENAME,
  DELETE and protection of unsaved edits.
- **Voltage Art**: four visualisations of the sound when the hands are off the panel, and a **Boot Art** start-up.
- USB MIDI in and out, TRS MIDI in. The first public builds are **USB-only** (no Bluetooth).

## Hardware

The **M-VAVE FM1** (fm1-base's "FM-1"), with one of the flash parts fm1-base supports. LESAEFM1 runs on
[fm1-base](https://github.com/charlesvestal/fm1-base) and [felucca-bsp](https://github.com/hugelton/felucca-bsp); it
does not change the instrument's hardware or the vendor's update loader.

## Building

On Linux or WSL2 (Ubuntu 24.04):

    sudo apt install -y build-essential python3 python3-pil git
    git clone --recursive https://github.com/charlesvestal/fm1-base ~/fm1-base
    git -C ~/fm1-base checkout c191340 && git -C ~/fm1-base submodule update
    sh ~/fm1-base/tools/setup_toolchain.sh

The tests (host simulator, no device needed; a few minutes):

    FM1_BASE=~/fm1-base sh tools/run_proto.sh

It runs the engine's unit tests, every scripted test of the instrument (plain and under ASan/UBSan), and writes the
simulator's WAVs and screenshots to `app/build/host/`.

The firmware package (USB-only):

    python3 ~/fm1-base/tools/build.py app --no-ble      # -> app/build/lesaefm1-usb.fwsc

## Installing

Install the package over USB with fm1-base's installer (`tools/fm1_install.py`, which needs `mido` and
`python-rtmidi`), or with fm1-base's web installer:

    python3 ~/fm1-base/tools/fm1_install.py app/build/lesaefm1-usb.fwsc

**Going back**: install M-VAVE's own firmware package the same way, or with M-VAVE's updater. If the instrument does
not start, hold **REC** while powering on: the chip's update mode, from which any package can be installed. After two
failed starts in a row the firmware opens a **safe mode** (no sound, USB on: reinstall from there).

Your presets, patterns and settings are kept across LESAEFM1 updates: their formats and flash addresses do not change
from one version to the next, and older data is migrated without being rewritten.

## Documentation

- `docs/TESTER_GUIDE.md`: a quick guide to the controls, for testers.
- `docs/SOURCE.md`: the exact source of a package and how to rebuild it.
- `docs/RELEASE.md`: what a release build still needs.

## Licence and credits

LESAEFM1's own code is licensed under the **Mozilla Public License 2.0** (`LICENSE`). It is built on fm1-base and
felucca-bsp (MPL-2.0) and uses TeX Gyre Heros (GUST Font License) and Barlow (SIL OFL 1.1). A firmware package also
carries three files of the JieLi AC79 SDK. Every component and its licence: `THIRD_PARTY.md`; notices: `NOTICE`;
credits: `CREDITS.md`; the fonts: `fonts/NOTICE.md`.
