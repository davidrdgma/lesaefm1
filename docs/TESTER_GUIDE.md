# LESAEFM1 — quick guide for testers

Thank you for testing LESAEFM1. This guide covers what you need to find your way around and what we would like you
to try. It is a beta: things may be wrong, and that is what we want to hear about.

## 1. Navigation

The panel has a button for each module, three encoders on top and four knobs below.

| Control | What it does |
| --- | --- |
| **Module buttons** | open a module at the page it was last on; its button stays lit |
| **SELECT** (encoder) | the module's pages (the footer shows "2 / 3") |
| **ALGO** (encoder) | the page's structural choice: a wave, a mode, a stage, a slot (the footer says what) |
| **PRESET** (encoder) | presets, from any page |
| **K1–K4** | the four values shown on the sliders |
| **SAVE** | save (short press) / SAVE AS (held) |
| **PLAY** | pattern play / stop (short); drone on / off (held) |
| **REC** | record a pattern (short); clear it (held, then REC again) |
| **OCT − / OCT +** | the keyboard's octave |

| Button | Pages (SELECT) |
| --- | --- |
| SEL | Complex oscillator: MAIN, MOD OSC, MOD DEST |
| ENV | Envelope |
| LFO | PULSER, UNCERTAINTY (LFO again: a manual pulse) |
| EDIT | Virtual Patch Field (PATCH), RANDOM PATCH |
| GLO | LEVELS (dual low pass gate), KEYBOARD, SETTINGS |
| SEQ | STEPS, STAGES (Voltage Sequencer), PATTERN (Pattern Sequencer) |
| FX | Spring reverb |
| ARP | ARPEGGIATOR, CLOCK |
| HOME | PERFORMANCE (the four macros), MACROS, EXPERIMENT |

## 2. Factory and user presets

- **Turn PRESET** to go through INIT, the 32 factory presets (Factory Collection 01, read-only) and your own.
  While the overlay is up, **turn ALGO** to jump between categories (the user presets in groups of 16).
- **Unsaved edits are protected**: with edits, the first PRESET turn only warns. Let go, then turn again to
  discard and load; ALGO instead reverts to the stored preset. Any other control cancels.
- **SAVE (short)** saves your user preset in place. Edits to a factory preset or INIT open **SAVE AS**.
- **SAVE (held)** opens SAVE AS. **ALGO** chooses the action:
  - **SAVE AS**: K1 the slot (U1–U64), K2 the cursor, K3 the letter, K4 the preset's pattern; SAVE writes.
    Another preset in that slot: SAVE asks, SAVE again within 3 s overwrites.
  - **RENAME**: K1 a user preset, K2/K3 its name; SAVE renames it (only the name).
  - **DELETE**: K1 a user preset; SAVE asks, SAVE again deletes. Deleting the preset in use keeps its sound
    (EDITED): SAVE puts it back.

## 3. Patterns: saving and recalling

- The pattern you play is kept at every SAVE. The **pattern bank** has 64 numbered slots (P01–P64).
- On the **PATTERN** page, **SAVE** stores a new pattern in the first empty slot, or an edited one back into its
  slot. **SAVE held** there opens SAVE TO / DELETE for patterns.
- **ALGO on PATTERN** loads the bank's patterns. Stopped: at once. Playing: at the end of the loop ("NEXT P05").
  A pattern not saved is protected as presets are (turn, let go, turn again).
- A preset can name a pattern (SAVE AS, K4). **SETTINGS K3, PATTERN RECALL**: SOUND (the default: presets never
  change the pattern) or +PATTERN (a preset with a pattern brings it, unless the pattern in use is not saved).

## 4. Arpeggiator and master clock

- **ARP → ARPEGGIATOR**: ALGO the mode, K1 SYNC (FREE / CLOCK), K2 DIVISION, K3 TEMPO (its own when FREE).
- **ARP → CLOCK**: ALGO SOURCE (INT / MIDI), K1 TEMPO, K2 the Pattern Sequencer's sync, K3 the Pulser's sync.
- On MIDI clock, the engines follow Start / Stop / Continue; if the clock stops arriving they hold (the keys
  still play) until it comes back.

## 5. Voltage Sequencer (five stages)

- **SEQ → STEPS**: ALGO ADVANCE (how it steps), K1 LENGTH (3–5 stages), K2 PITCH, K3 TIMBRE.
- **SEQ → STAGES**: ALGO the stage, K1 its VALUE, K2 its PULSE, K3/K4 the Pulser's PERIOD and MODE.
- **SEQ again**: one manual step. **HOME held + SEQ**: back to stage 1.

## 6. Pattern Sequencer: LIVE and STEP

- **SEQ → PATTERN**: K1 MODE (LIVE / STEP), K2 LENGTH, K3 DIVISION, K4 TEMPO (shown only when on the clock).
- **LIVE**: REC (short), play: the take starts at your first note; REC ends it, PLAY ends it and plays.
- **STEP**: REC (short), each key fills a step; ALGO adds rests (+) or goes back (−); REC or PLAY ends it.
- **REC held**: "CLEAR PATTERN?"; REC again clears.

## 7. RANDOM PATCH, MUTATE and EVOLVE

- **EDIT → RANDOM PATCH**: ALGO the profile (ORGANIC, RHYTHMIC, CHAOTIC, DRONE, NOISE).
  K1 up GENERATE / down RESTORE (asks); K2 INTENSITY; K3 up MUTATE / down CLEAR (asks); K4 EVOLVE (up starts,
  further up faster; down stops).
- **EVOLVE by profile**: on an empty patch it first makes the profile's fewest cords. At RATE 8 ORGANIC changes
  gradually within a few seconds; DRONE slowly but continuously (an event every ~1.5 s, a long glide: clearly
  different within ~10 s); RHYTHMIC moves one cord per beat through accent levels (on the pulser, the sequencer or
  the arpeggiator, MIDI clock included; with no beat, on its own time after 2 s); CHAOTIC and NOISE jump, re-route
  and add or remove cords. Also at INTENSITY 50 %, more gently; lower RATEs are slower. A cord whose source is not
  moving (e.g. the modulator at audio rate, the pulser off) gets a moving source. Cords from PRESSURE only move the
  sound while you press. INTENSITY 0: nothing changes.
- **GENERATE's glide**: no tick when GENERATE (or RESTORE) moves a connection you already have to another slot, or
  turns an OFF cord ON: the old one fades out before the new one fades in. Try a cord of your own (PATCH page, e.g.
  ENV -> TIMBRE 60 %) then GENERATE in ORGANIC a few times. After loading a preset, EVOLVE moves its cords around
  their own depths, not around the previous patch's.
- **HOME → EXPERIMENT**: K1 up takes a SNAPSHOT, down RECALLS it; K2 AMOUNT; K3 up MUTATE (a variation of the
  whole sound); K4 FREEZE (the random voltages hold).
- None of these write to the flash: SAVE keeps the result as any edit.

## 8. Voltage Art

After 30 s with the hands off the panel, the screen shows the sound. **GLO → SETTINGS**: K1 chooses the
visualisation (SCOPE, XY, RANDOM, ART, OFF), K2 up previews it. Any control brings the page back. SAVE there keeps
the choice.

## 9. When something goes wrong

- **A sound you can't get out of**: load INIT (PRESET to the start) or turn MASTER down.
- **The instrument does not start, or restarts**: after two failed starts it opens **SAFE MODE** (no sound, USB on):
  PLAY tries again, REC enters update mode. Reinstall the package from there.
- **To install anything from scratch**: hold **REC while powering on** (update mode), then install.
- **To go back to M-VAVE's firmware**: install M-VAVE's package (README, "Installing").
- Presets, patterns and settings survive updates and power cuts during a save (the save before is kept).

## 10. Reporting an issue

Please include:

1. The firmware build (the package name, or the commit) and what you did just before.
2. What you expected and what happened; whether it happens again with the same steps.
3. A photo or video of the screen if it shows something wrong; a short recording if it sounds wrong.
4. For a crash: the crash screen as it is (it names where it stopped), and whether the instrument restarted.

Send reports through the channel the maintainer gave you for the beta (the repository's issue tracker once it is
public).
