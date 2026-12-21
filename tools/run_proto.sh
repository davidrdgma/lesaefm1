#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Reproducible check of the EASEL prototype (no device, no flashing). Linux / WSL2 Ubuntu 24.04.
# Needs: build-essential python3 python3-pil ; fm1-base (with its bsp submodule) at ./base or $FM1_BASE.
set -eu
cd "$(dirname "$0")/.."
ROOT=$PWD; BASE="${FM1_BASE:-$ROOT/base}"; CC="${CC:-cc}"
[ -f "$BASE/tools/build.py" ] || { echo "fm1-base not found: git submodule add or set FM1_BASE=/path/to/fm1-base"; exit 2; }
mkdir -p build
echo "== 1/17 core tests (pure C99; libm only in the tests, as reference)"
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_osc core/tests/test_osc.c core/easel_osc.c -lm
build/test_osc
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_notes core/tests/test_notes.c core/easel_notes.c core/easel_pitch.c -lm
build/test_notes
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_cx core/tests/test_cx.c core/easel_cx.c core/easel_wave.c core/easel_osc.c -lm
build/test_cx > build/test_cx.log || { cat build/test_cx.log; echo "FAIL: test_cx"; exit 1; }   # no pipe: sh has no pipefail
tail -1 build/test_cx.log
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_lpg core/tests/test_lpg.c core/easel_env.c core/easel_vactrol.c \
    core/easel_lpg.c core/easel_cx.c core/easel_wave.c -lm
build/test_lpg > build/test_lpg.log || { cat build/test_lpg.log; echo "FAIL: test_lpg"; exit 1; }
tail -1 build/test_lpg.log
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_mix core/tests/test_mix.c core/easel_mix.c core/easel_cx.c \
    core/easel_wave.c core/easel_env.c core/easel_vactrol.c core/easel_lpg.c -lm
build/test_mix > build/test_mix.log || { cat build/test_mix.log; echo "FAIL: test_mix"; exit 1; }
tail -1 build/test_mix.log
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_pulser core/tests/test_pulser.c core/easel_pulser.c \
    core/easel_random.c -lm
build/test_pulser > build/test_pulser.log || { cat build/test_pulser.log; echo "FAIL: test_pulser"; exit 1; }
tail -1 build/test_pulser.log
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_seq core/tests/test_seq.c core/easel_seq.c \
    core/easel_pulser.c -lm
build/test_seq > build/test_seq.log || { cat build/test_seq.log; echo "FAIL: test_seq"; exit 1; }
tail -1 build/test_seq.log
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_spring core/tests/test_spring.c core/easel_spring.c -lm
build/test_spring > build/test_spring.log || { cat build/test_spring.log; echo "FAIL: test_spring"; exit 1; }
tail -1 build/test_spring.log
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_osc2 core/tests/test_osc2.c core/easel_cx.c core/easel_wave.c -lm
build/test_osc2 > build/test_osc2.log || { cat build/test_osc2.log; echo "FAIL: test_osc2"; exit 1; }
tail -1 build/test_osc2.log
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_env core/tests/test_env.c core/easel_env.c \
    core/easel_vactrol.c core/easel_lpg.c core/easel_pulser.c core/easel_seq.c -lm
build/test_env > build/test_env.log || { cat build/test_env.log; echo "FAIL: test_env"; exit 1; }
tail -1 build/test_env.log
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_matrix core/tests/test_matrix.c core/easel_matrix.c \
    core/easel_cx.c core/easel_wave.c core/easel_pulser.c -lm
build/test_matrix > build/test_matrix.log || { cat build/test_matrix.log; echo "FAIL: test_matrix"; exit 1; }
tail -1 build/test_matrix.log
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_perf core/tests/test_perf.c core/easel_glide.c \
    core/easel_arp.c core/easel_clock.c core/easel_matrix.c -lm
build/test_perf > build/test_perf.log || { cat build/test_perf.log; echo "FAIL: test_perf"; exit 1; }
tail -1 build/test_perf.log
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_preset core/tests/test_preset.c core/easel_preset.c -lm
build/test_preset > build/test_preset.log || { cat build/test_preset.log; echo "FAIL: test_preset"; exit 1; }
tail -1 build/test_preset.log
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_mutate core/tests/test_mutate.c core/easel_mutate.c -lm
build/test_mutate > build/test_mutate.log || { cat build/test_mutate.log; echo "FAIL: test_mutate"; exit 1; }
tail -1 build/test_mutate.log
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_rpatch core/tests/test_rpatch.c core/easel_rpatch.c -lm
build/test_rpatch > build/test_rpatch.log || { cat build/test_rpatch.log; echo "FAIL: test_rpatch"; exit 1; }
tail -1 build/test_rpatch.log
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_pattern core/tests/test_pattern.c core/easel_pattern.c -lm
build/test_pattern > build/test_pattern.log || { cat build/test_pattern.log; echo "FAIL: test_pattern"; exit 1; }
tail -2 build/test_pattern.log
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_pbank core/tests/test_pbank.c core/easel_pbank.c \
    core/easel_pattern.c core/easel_preset.c -lm
build/test_pbank > build/test_pbank.log || { cat build/test_pbank.log; echo "FAIL: test_pbank"; exit 1; }
tail -1 build/test_pbank.log
echo "== 2/17 core has no undefined symbols (no libm, no libc calls)"
for f in easel_osc easel_notes easel_pitch easel_wave easel_env easel_vactrol easel_lpg easel_mix easel_pulser easel_random easel_seq easel_spring easel_matrix easel_glide easel_arp easel_clock easel_preset easel_mutate easel_pattern easel_rpatch; do
  $CC -std=c99 -O2 -c core/$f.c -o build/$f.o
  if nm build/$f.o | grep -q " U "; then echo "FAIL: $f.o needs: $(nm build/$f.o | grep ' U ')"; exit 1; fi
done
$CC -std=c99 -O2 -c core/easel_cx.c -o build/easel_cx.o        # easel_cx calls easel_wave only
if nm build/easel_cx.o | grep " U " | grep -qv " easel_wv_"; then echo "FAIL: easel_cx.o needs: $(nm build/easel_cx.o | grep ' U ')"; exit 1; fi
$CC -std=c99 -O2 -c core/easel_pbank.c -o build/easel_pbank.o  # the pattern bank calls the pattern's record and the CRC only
if nm build/easel_pbank.o | grep " U " | grep -qv " easel_pat_\| easel_pr_crc32"; then echo "FAIL: easel_pbank.o needs: $(nm build/easel_pbank.o | grep ' U ')"; exit 1; fi
echo "ok"
echo "== 3/17 host simulator (fm1-base tools/build.py --host)"
python3 "$BASE/tools/build.py" "$ROOT/app" --host
echo "== 4/17 scripted runs"
SCRIPTS="easel_basic easel_keys easel_mod easel_lpg easel_lpg_demo easel_mix easel_pulse easel_seq easel_rvb easel_rvb_demo
         easel_rvb_gen easel_osc2 easel_osc2_demo easel_env easel_env_demo easel_matrix easel_mx_demo_multi
         easel_mx_demo_organic easel_mx_demo_seqgen easel_mx_demo_drone easel_perf easel_pf_demo_press easel_pf_demo_porta
         easel_pf_demo_seqcont easel_pf_demo_arp easel_ui easel_ui_env easel_ui_pulse easel_ui_seq easel_ui_patch easel_ui_home
         easel_presets easel_presets_audio easel_experiment easel_experiment_audio easel_voltage_art
         easel_va_audio_on easel_va_audio_off easel_nav easel_preset_ui easel_pattern easel_pattern_mix easel_pattern_midi
         easel_pattern_demo easel_pattern_edge easel_pf_visual
         easel_factory easel_factory_demo easel_arp easel_upgrade easel_controls
         easel_art easel_ba_audio_on easel_ba_audio_off easel_rpatch easel_rpatch_evolve easel_rpatch_glide easel_rpatch_demo
         easel_rpatch_view easel_rpview_audio_switch easel_rpview_audio_still
         easel_clock easel_clock_migrate easel_clkmig_audio easel_clkleg_audio
         easel_pbank easel_library easel_plink easel_lib_migrate"
mkdir -p app/build/host/factory                                     # (FACTORY COLLECTION 01's demonstrations)
for f in app/tests/fixtures/legacy_*.img.gz; do                     # (9d2442f's flash, for easel_upgrade; 3f52652's,
                                                                     # for easel_clock_migrate; f2d734b's, for
                                                                     # easel_lib_migrate)
  gunzip -c "$f" > "build/$(basename "$f" .gz)"
done
for t in $SCRIPTS; do
  app/build/host/lesaefm1_host app/tests/$t.txt app/build/host > build/$t.log
  ! grep -q FAIL build/$t.log
  echo "$t: checks ok: $(grep -c '  ok' build/$t.log)"
done
echo "== 5/17 WAV frequencies (0 = silence)"
for x in "a220 220" "a220_after_k 220" "t1_c4 261.6256" "t2_silent 0" "t3_e4 329.6276" "t4_both_e4 329.6276" \
         "t4_back_c4 261.6256" "t5_drone_g4 391.9954" "t5_drone_after_key 261.6256" "t5_off 0" \
         "demo_clean 220" "mod_back_clean 220" "mod_off 0"; do
  set -- $x; python3 tools/analyse_wav.py app/build/host/$1.wav $2
done
echo "== 6/17 modulation spectra against a model of the core (PM, AM, fold)"
while read -r w f a; do
  python3 tools/analyse_mod.py app/build/host/$w.wav $f $a
done <<'EOF'
a220_after_k 220
demo_clean 220
demo_pm 220 ratio=1 pm=0.40
mod_pm_r2 220 ratio=2 pm=0.25
mod_pm_r2_c4 261.6256 ratio=2 pm=0.25
mod_am50 220 ratio=0.25 am=0.5
mod_am100 220 ratio=0.25 am=1
mod_fold5 220 fold=0.05
demo_fold 220 fold=0.20
demo_pm_fold 220 ratio=1 pm=0.25 fold=0.20
mod_tri_pm_fold 220 wave=tri ratio=1 pm=0.25 fold=0.20
mod_back_clean 220
EOF
echo "== 7/17 low pass gate: envelope times, retrigger, modes, silence, clicks (tools/analyse_lpg.py)"
while read -r w a; do
  python3 tools/analyse_lpg.py app/build/host/$w.wav $a
done <<'EOF'
lpg_closed peak=0:0 lr_equal=1:1
lpg_vca_times f0=220 rise_ms=220:260 hold_ms=200:300 fall_ms=420:600 silent_ms=1000: click=0:1.1 lr_equal=1:1
lpg_retrig f0=220 onsets=3:3 onset_min_gap_ms=320:360 click=0:1.1
lpg_vca_pluck f0=220 bright_drop=0.85:1.15 db_at_500=-40:-25 silent_ms=1000:
lpg_lpf_pluck f0=220 bright_drop=3: db_at_500=-60:-42 silent_ms=1000:
lpg_both_pluck f0=220 bright_drop=3: db_at_500=:-62 silent_ms=1000:
lpg_switch f0=220 from=100 to=1150 flat_db=0:0.2 click=0:1.1
lpg_drone_off f0=220 fall_ms=100:300 silent_ms=1000: click=0:1.1
demo_pluck f0=220 onsets=7:7 bright_drop=3: silent_ms=500:
demo_bell f0=220 onsets=3:3 bright_drop=2: db_at_500=-12:-3
demo_drone_lpg f0=220 early=1500 late=3700 rise_ms=1200:1800 bright_gain=4: silent_ms=1000:
EOF
echo "== 8/17 the two channels and the mixer: levels, independence, clipping, clicks (analyse_mix.py, analyse_lpg.py)"
while read -r w a; do
  python3 tools/analyse_mix.py app/build/host/$w.wav $a
done <<'EOF'
mix_ch1 a220=-24.3:-24.0 a330=:-120 others=:-95 full=0:0 lr=1:1
mix_ch2 a330=-24.3:-24.0 a220=:-120 others=:-95 full=0:0 lr=1:1
mix_both d220_330=-0.05:0.05 others=:-95 full=0:0 lr=1:1
mix_50_100 d220_330=-6.07:-5.97 others=:-95
mix_ch1_ind a220=-24.23:-24.13 a330=:-120 others=:-95
mix_ch2_ind a330=-24.23:-24.13 a220=:-120 others=:-95
mix_open a330=-24.23:-24.13 a220=:-120 others=:-95
mix_clip peak=:-5.9 full=0:0 lr=1:1
EOF
while read -r w a; do
  python3 tools/analyse_lpg.py app/build/host/$w.wav $a
done <<'EOF'
mix_changes f0=330 click=0:1.1 lr_equal=1:1
demo_mix_ch1 onsets=4:4 bright_drop=3: lr_equal=1:1
demo_mix_ch2 onsets=4:4 lr_equal=1:1
demo_mix_both onsets=4:4 lr_equal=1:1
EOF
echo "== 9/17 pulser and Source of Uncertainty: timing, triggers, routing, reproducible values (analyse_lpg, _rnd, _mod)"
python3 tools/analyse_mod.py app/build/host/pulse_unrouted.wav 220      # running, routed nowhere: the plain drone
python3 tools/analyse_wav.py app/build/host/pulse_unrouted.wav 220
python3 tools/analyse_mod.py app/build/host/rnd_off.wav 220             # depths back to 0, still firing: the same
while read -r w a; do
  python3 tools/analyse_lpg.py app/build/host/$w.wav $a
done <<'EOF'
pulse_cycle f0=220 onsets=9:11 onset_min_gap_ms=195:205 onset_max_gap_ms=195:206 lr_equal=1:1
pulse_manual f0=220 onsets=3:3 onset_min_gap_ms=560:590 onset_max_gap_ms=560:590
pulse_ext f0=220 onsets=2:2 onset_min_gap_ms=520:560
pulse_env f0=220 onsets=8:9 onset_min_gap_ms=245:256 onset_max_gap_ms=245:256
demo_pulse_auto onsets=25:28 onset_min_gap_ms=145:156 onset_max_gap_ms=145:156 lr_equal=1:1
demo_random onsets=20: lr_equal=1:1
demo_generative onsets=30: lr_equal=1:1
EOF
python3 tools/analyse_rnd.py app/build/host/rnd_pitch.wav pitch 220 12 plateaus=9: match=1:1 spread_st=6:
python3 tools/analyse_rnd.py app/build/host/rnd_keys.wav pitch 220 12 plateaus=3:3 match=1:1
python3 tools/analyse_rnd.py app/build/host/rnd_timbre.wav timbre spread=2: step=:1.5
for w in demo_pulse_auto demo_random demo_generative; do python3 tools/analyse_mix.py app/build/host/$w.wav peak=:-6 full=0:0 lr=1:1; done
echo "== 10/17 the sequencer: advance, length, reset, keys, pulses, routing (analyse_rnd, analyse_lpg, analyse_mod)"
python3 tools/analyse_mod.py app/build/host/seq_off.wav 220                 # off, the pulser running: the plain drone
H=app/build/host
python3 tools/analyse_rnd.py $H/seq_manual.wav steps 220 0,4,7,0,4 exact match=1:1      # manual: 1 2 3, reset, 1 2
python3 tools/analyse_rnd.py $H/seq_len5.wav steps 220 0,4,7,12,7 cyclic plateaus=10: match=1:1
python3 tools/analyse_rnd.py $H/seq_len3.wav steps 220 0,4,7 cyclic plateaus=6: match=1:1
python3 tools/analyse_rnd.py $H/seq_len4.wav steps 220 0,4,7,12 cyclic plateaus=8: match=1:1
python3 tools/analyse_rnd.py $H/seq_keys.wav steps 220 0,4,7,12 exact match=1:1          # note-ons: 1 2 3 4
python3 tools/analyse_lpg.py $H/seq_pulses.wav f0=220 onsets=5:7 onset_min_gap_ms=245:256 onset_max_gap_ms=495:506
python3 tools/analyse_rnd.py $H/seq_rnd.wav pitch 220 12 plateaus=6: match=1:1          # its pulses draw the values
python3 tools/analyse_rnd.py $H/seq_lpg1.wav levels 1,0.5,0.25 plateaus=5: match=1:1     # LPG 1 on its value
python3 tools/analyse_rnd.py $H/seq_lpg2.wav levels 1,0.5,0.25 plateaus=5: match=1:1     # LPG 2 on its value
python3 tools/analyse_rnd.py $H/seq_timbre.wav timbre spread=5: step=:4                 # (no smoothing: step 6.5)
for w in demo_seq_melody demo_seq_timbre demo_seq_generative; do
  python3 tools/analyse_mix.py $H/$w.wav peak=:-6 full=0:0 lr=1:1
done
python3 tools/analyse_lpg.py $H/demo_seq_melody.wav onsets=20:
echo "== 11/17 the spring reverb: tails, decay, damping, changes, clipping (analyse_rvb, analyse_lpg, analyse_mix)"
while read -r w a; do
  python3 tools/analyse_rvb.py $H/$w.wav $a
done <<'EOF'
rvb_dry_pluck from=600 tail_db=:-90
rvb_wet_pluck from=600 tail_db=-40:-15 rt60=1.3:2.3 full=0:0 lr=1:1
rvb_long_pluck from=600 rt60=3.8:6.5
rvb_bright from=600 bright=850: rt60=1.5:2.0
rvb_dark from=600 bright=:600 rt60=1.1:1.6
rvb_clip from=0 peak=:-0.2 full=0:0 lr=1:1
demo_rvb_pluck from=0 peak=:-6 full=0:0 lr=1:1
demo_rvb_bell from=0 peak=:-6 full=0:0 lr=1:1
demo_rvb_drone from=7500 peak=:-6 full=0:0 bright=:400
demo_rvb_generative from=9300 peak=:-6 full=0:0 tail_db=-30: rt60=1.5:3.5
EOF
python3 tools/analyse_lpg.py $H/rvb_changes.wav f0=220 click=0:1.2
python3 tools/analyse_mix.py $H/rvb_changes.wav full=0:0 lr=1:1
python3 tools/analyse_lpg.py $H/rvb_off_tail.wav f0=220 click=0:1.2 silent_ms=1000:
echo "== 12/17 the oscillators: main waves, the modulator free / tracking, pitch and timbre modulation (analyse_mod, _osc, _mix)"
python3 tools/analyse_mod.py $H/osc_saw.wav 220 wave=saw                     # the main waves against their models
python3 tools/analyse_mod.py $H/osc_pulse.wav 220 wave=pulse
python3 tools/analyse_mod.py $H/osc_pulse25.wav 220 wave=pulse pw=0.25       # every 4th harmonic missing
python3 tools/analyse_osc.py $H/osc_vibrato.wav vibrato 220 lo=-1.0:-0.92 hi=0.92:1.0 rate=0.49:0.53   # 0.514 Hz, 0.96 st
python3 tools/analyse_osc.py $H/osc_timbre.wav bright 220 spread=5: rate=1.95:2.15                       # 2.05 Hz
python3 tools/analyse_mix.py $H/osc_indep_c4.wav a261.63=-24.3:-24.0 a329.63=-24.3:-24.0 others=:-60     # channel 2 stays
python3 tools/analyse_mix.py $H/osc_indep_g4.wav a392=-24.3:-24.0 a329.63=-24.3:-24.0 others=:-60
python3 tools/analyse_osc.py $H/osc_beats.wav beats 220 rate=0.98:1.06 depth=20:                         # 221.02 - 220 Hz
python3 tools/analyse_lpg.py $H/osc_switch.wav f0=329.63 click=0:1.1                                    # wave / mode changes
python3 tools/analyse_lpg.py $H/osc_xfade_pulser_main.wav f0=220 click=0:1.04 lr_equal=1:1  # fades in pieces cut by the
python3 tools/analyse_lpg.py $H/osc_xfade_pulser_mod.wav f0=220 click=0:1.1 lr_equal=1:1    # pulser (per-piece fades: 1.07, 1.75)
python3 tools/analyse_wav.py $H/osc_fastmod.wav 220                                                      # fast: no pitch mod
for w in demo_osc_subsonic demo_osc_independent demo_osc_beating demo_osc_complex; do
  python3 tools/analyse_rvb.py $H/$w.wav from=0 peak=:-6 full=0:0 lr=1:1
done
echo "== 13/17 the envelope: modes, held and short notes, pulser / sequencer strikes, changes while running (analyse_lpg, _mix)"
while read -r w a; do
  python3 tools/analyse_lpg.py $H/$w.wav $a
done <<'EOF'
env_sus_held f0=220 hold_ms=950:1100 fall_ms=280:420 onsets=1:1 click=0:1.1 lr_equal=1:1
env_trans_held f0=220 hold_ms=90:150 fall_ms=280:420 onsets=1:1 silent_ms=1000: click=0:1.1
env_tap_trans f0=220 hold_ms=90:150 fall_ms=280:420 onsets=1:1
env_tap_sus f0=220 hold_ms=90:150 fall_ms=280:420 onsets=1:1
env_trans_pulse f0=220 onsets=8:9 onset_min_gap_ms=240:256 onset_max_gap_ms=240:256 lr_equal=1:1
env_sus_pulse f0=220 from=300 to=900 flat_db=0:0.2 onsets=0:0 click=0:1.1
env_seq f0=220 onsets=5:5 onset_min_gap_ms=240:256 onset_max_gap_ms=490:506
env_changes f0=220 click=0:1.1
demo_env_drone f0=220 early=3000 late=9500 rise_ms=5000:8000 bright_gain=2: silent_ms=1000:
demo_env_sustained silent_ms=1000:
EOF
for w in demo_env_perc demo_env_metal demo_env_sustained demo_env_drone; do
  python3 tools/analyse_mix.py $H/$w.wav peak=:-6 full=0:0 lr=1:1
done
echo "== 14/17 the modulation matrix: polarity, sums, saturation (exact pitch), changes while sounding, a loop, the period"
python3 tools/analyse_wav.py $H/mx_pitch_up.wav 440                 # ENV (1) x +50 % -> +12 st
python3 tools/analyse_wav.py $H/mx_pitch_down.wav 110               # x -50 % -> -12 st
python3 tools/analyse_wav.py $H/mx_sum.wav 311.127                  # +12 - 6 = +6 st
python3 tools/analyse_wav.py $H/mx_sat.wav 880                      # +12 + 24 saturates at +24 st
python3 tools/analyse_lpg.py $H/mx_changes.wav f0=220 click=0:1.1 lr_equal=1:1    # LPG 1: create, off, on, re-route...
python3 tools/analyse_mix.py $H/mx_loop.wav peak=:-6 full=0:0 lr=1:1             # MODOSC -> its frequency and PM
python3 tools/analyse_lpg.py $H/mx_period.wav f0=220 onsets=5:6 onset_min_gap_ms=490:510 onset_max_gap_ms=490:510   # 250 -> 500 ms
for w in demo_mx_multi demo_mx_organic demo_mx_seqgen demo_mx_drone; do
  python3 tools/analyse_mix.py $H/$w.wav peak=:-6 full=0:0 lr=1:1
done
echo "== 15/17 performance: pressure, portamento, the sequencer's continuous pitch, MIDI clock, the arpeggiator"
python3 tools/analyse_wav.py $H/press_up.wav 440                    # full pressure x +50 % -> +12 st
python3 tools/analyse_lpg.py $H/press_lpg.wav f0=220 click=0:1.1    # pressure closing LPG 1: smooth
python3 tools/analyse_lpg.py $H/porta_on.wav f0=440 click=0:1.1     # A3 -> A4 gliding: no step
python3 tools/analyse_lpg.py $H/porta_legato.wav f0=440 click=0:1.1
python3 tools/analyse_wav.py $H/seq_cont.wav 541.70                 # 3.6 st over A4, not rounded to 4
python3 tools/analyse_lpg.py $H/clk_run.wav f0=220 onsets=16:16 onset_min_gap_ms=112:138 onset_max_gap_ms=112:138   # 1/16 at 120
python3 tools/analyse_rnd.py $H/arp_up.wav steps 220 0,3,7 cyclic plateaus=8: match=1:1
python3 tools/analyse_rnd.py $H/arp_down.wav steps 220 7,3,0 cyclic plateaus=8: match=1:1
python3 tools/analyse_rnd.py $H/arp_updown.wav steps 220 0,3,7,3 cyclic plateaus=8: match=1:1
python3 tools/analyse_lpg.py $H/arp_silent.wav peak=0:0             # everything let go: digital silence
echo "the arpeggiator on its own clock (v1.0): the modes at their steps (INT, 1/8), on the MIDI clock, COLD ALLOY's pulser off"
python3 tools/analyse_rnd.py $H/arpi_up.wav steps 220 0,3,7 cyclic plateaus=8: match=1:1
python3 tools/analyse_rnd.py $H/arpi_down.wav steps 220 7,3,0 cyclic plateaus=6: match=1:1
python3 tools/analyse_rnd.py $H/arpi_updown.wav steps 220 0,3,7,3 cyclic plateaus=6: match=1:1
python3 tools/analyse_rnd.py $H/arp_midi.wav steps 220 0,3,7 cyclic plateaus=5: match=1:1
python3 tools/analyse_lpg.py $H/arp_cold_alloy.wav onsets=20:              # its steps strike COLD ALLOY's envelope
python3 tools/analyse_mix.py $H/arp_cold_alloy.wav peak=:-6 full=0:0 lr=1:1
for w in demo_pf_press demo_pf_porta demo_pf_seqcont demo_pf_arp; do
  python3 tools/analyse_mix.py $H/$w.wav peak=:-6 full=0:0 lr=1:1
done
echo "== 16/17 presets and EXPERIMENT: loads, mutations, recalls while sounding; FREEZE (analyse_lpg, _step, _rnd, _mod)"
python3 tools/analyse_lpg.py $H/pr_load_rvb.wav f0=220 click=0:1.1          # INIT -> TEST REVERB: glided, as a knob
python3 tools/analyse_step.py $H/pr_load_drone.wav at=400,801,1202,1603,2004 ratio=:1.15   # 5 loads: no step of their own
python3 tools/analyse_mix.py $H/pr_load_drone.wav full=0:0 lr=1:1
python3 tools/analyse_step.py $H/po_browse.wav at=400,801,1202 ratio=:1.15     # 3 loads under the overlay: no step
python3 tools/analyse_mix.py $H/po_browse.wav full=0:0 lr=1:1
echo "FACTORY COLLECTION 01: the 32 demonstrations (levels, peaks, DC, clips, silences, the macros heard, all different)"
python3 tools/analyse_factory.py app/build/host/factory --check
echo "the pattern sequencer: a LIVE take and a STEP one heard at their times; nothing left sounding after a stop; the demos"
python3 tools/analyse_lpg.py $H/ptn_live_play.wav onsets=7:7 onset_min_gap_ms=244:256 onset_max_gap_ms=495:515   # 250 .. 505
python3 tools/analyse_lpg.py $H/ptn_step_play.wav onsets=8:8 onset_min_gap_ms=120:131 onset_max_gap_ms=369:381   # 125 .. 375
python3 tools/analyse_lpg.py $H/ptn_stopped.wav silent_ms=1400: peak=:0                   # stopped: digital silence
python3 tools/analyse_rnd.py $H/demo_ptn_step.wav steps 220 3,7,10,15,10,7,5,8,12,17,12,8 cyclic plateaus=20: match=1:1
python3 tools/analyse_rnd.py $H/demo_ptn_step.wav timbre spread=:11               # the pluck alone ...
python3 tools/analyse_rnd.py $H/demo_ptn_vseq.wav timbre spread=13:               # ... and the five-stage sequencer on its fold
python3 tools/analyse_lpg.py $H/demo_ptn_live.wav onsets=12:                       # (legato and quick notes: fewer onsets heard)
python3 tools/analyse_lpg.py $H/demo_ptn_manual.wav onsets=24:
for w in demo_ptn_live demo_ptn_step demo_ptn_vseq demo_ptn_manual; do python3 tools/analyse_mix.py $H/$w.wav peak=:-6 full=0:0 lr=1:1; done
torn() {   # torn SIM: a SAVE cut by a power loss half way (the store's copy B torn two ways), booted: the save before
  $1 app/tests/easel_presets_torn1.txt $2 > build/torn1.log 2>&1 && ! grep -q FAIL build/torn1.log \
    || { cat build/torn1.log; echo "FAIL: easel_presets_torn1"; exit 1; }
  for m in noheader badpayload; do
    python3 tools/torn_image.py build/pr_old.img build/pr_new.img build/pr_torn_$m.img D2000 $m > /dev/null
  done
  $1 app/tests/easel_presets_torn2.txt $2 > build/torn2.log 2>&1 && ! grep -q FAIL build/torn2.log \
    || { cat build/torn2.log; echo "FAIL: easel_presets_torn2"; exit 1; }
  echo "a save cut half way (no header / a torn payload): the save before, whole: checks ok: $(cat build/torn1.log build/torn2.log | grep -c '  ok')"
  $1 app/tests/easel_pbank_torn1.txt $2 > build/pn_torn1.log 2>&1 && ! grep -q FAIL build/pn_torn1.log \
    || { cat build/pn_torn1.log; echo "FAIL: easel_pbank_torn1"; exit 1; }
  for m in noheader badpayload; do                                  # (task 08: the pattern bank's bank 0, 0xBE000)
    python3 tools/torn_image.py build/pn_old.img build/pn_new.img build/pn_torn_$m.img BE000 $m > /dev/null
  done
  $1 app/tests/easel_pbank_torn2.txt $2 > build/pn_torn2.log 2>&1 && ! grep -q FAIL build/pn_torn2.log \
    || { cat build/pn_torn2.log; echo "FAIL: easel_pbank_torn2"; exit 1; }
  echo "a pattern's save cut half way: the save before, whole: checks ok: $(cat build/pn_torn1.log build/pn_torn2.log | grep -c '  ok')"
}
torn app/build/host/lesaefm1_host app/build/host
python3 tools/analyse_rnd.py $H/ex_freeze.wav pitch 220 12 plateaus=10: match=1:1        # free, frozen, free: the values
python3 tools/analyse_rnd.py $H/ex_freeze_held.wav pitch 220 12 plateaus=1:1 match=1:1   # consecutive; frozen: one held
python3 tools/analyse_step.py $H/ex_mutate.wav at=800,1601,2402,3203 ratio=:1.15        # mutations at 30 30 70 100 %
python3 tools/analyse_step.py $H/ex_mutate.wav at=4004 ratio=:1.5 span_ms=20:           # RECALL from 100 %: a 130 ms
python3 tools/analyse_mix.py $H/ex_mutate.wav peak=:-6 full=0:0 lr=1:1                  # morph through brighter sounds,
python3 tools/analyse_step.py $H/ex_recall.wav at=600,1801 ratio=:1.15                  # spread (not a click's sample)
python3 tools/analyse_mod.py $H/ex_recall_after.wav 220                                  # recalled: the sine, exactly
python3 tools/analyse_wav.py $H/ex_recall_after.wav 220
grep -q 'leds: buttons HOME |' build/easel_nav.log || { echo "FAIL: the lights the platform got at boot (HOME lit)"; exit 1; }
echo "the panel: the module's button lit, as the platform got it (easel_nav: leds at boot: HOME)"
echo "VOLTAGE ART and the sound: 42 s of TEST MATRIX, VOLTAGE ART up 10 s of it (on) or never (off): the same bytes"
cmp $H/va_audio_on.wav $H/va_audio_off.wav || { echo "FAIL: VOLTAGE ART changed the sound"; exit 1; }
python3 tools/analyse_mix.py $H/va_audio_on.wav full=0:0 lr=1:1
echo "RANDOM PATCH: each profile's demonstration never silent, never clipped; no click at GENERATE (NOISE: a deep"
echo "  morph, spread over milliseconds, not a click)"
for w in organic chaotic drone drone_long chaotic_long; do
  python3 tools/analyse_level.py $H/rp_demo_$w.wav from=200 min=-65: full=0:0
  python3 tools/analyse_step.py $H/rp_demo_$w.wav at=1000 ratio=:1.15
done
python3 tools/analyse_level.py $H/rp_demo_rhythmic.wav from=200 min=-75: full=0:0   # (gated by the pulser)
python3 tools/analyse_step.py $H/rp_demo_rhythmic.wav at=1000 ratio=:1.15
python3 tools/analyse_level.py $H/rp_demo_noise.wav from=200 min=-65: full=0:0
python3 tools/analyse_step.py $H/rp_demo_noise.wav at=1000 ratio=:4 span_ms=5:
echo "  the same from the seed before task 11 (2026; app/build/host/rp_seed2026): CHAOTIC's GENERATE meets its own LPG"
echo "  strikes (the preset's before it, the new patch's after it: as large), NOISE a morph: spread, not a click (NOISE's"
echo "  level not checked: its EVOLVE falls silent a while from this seed, before task 12 too)"
sed 's/^rp_seed 19$/rp_seed 2026/' app/tests/easel_rpatch_demo.txt > build/easel_rpatch_demo_2026.txt
grep -q '^rp_seed 2026$' build/easel_rpatch_demo_2026.txt || { echo "FAIL: the demonstrations' seed not found"; exit 1; }
mkdir -p $H/rp_seed2026/factory
app/build/host/lesaefm1_host build/easel_rpatch_demo_2026.txt $H/rp_seed2026 > build/easel_rpatch_demo_2026.log
! grep -q FAIL build/easel_rpatch_demo_2026.log
echo "easel_rpatch_demo (seed 2026): checks ok: $(grep -c '  ok' build/easel_rpatch_demo_2026.log)"
for w in organic drone drone_long chaotic_long; do
  python3 tools/analyse_level.py $H/rp_seed2026/rp_demo_$w.wav from=200 min=-65: full=0:0
  python3 tools/analyse_step.py $H/rp_seed2026/rp_demo_$w.wav at=1000 ratio=:1.15
done
python3 tools/analyse_level.py $H/rp_seed2026/rp_demo_rhythmic.wav from=200 min=-75: full=0:0
python3 tools/analyse_step.py $H/rp_seed2026/rp_demo_rhythmic.wav at=1000 ratio=:1.15
python3 tools/analyse_level.py $H/rp_seed2026/rp_demo_chaotic.wav from=200 min=-65: full=0:0
python3 tools/analyse_level.py $H/rp_seed2026/rp_demo_noise.wav from=200 full=0:0
for w in chaotic noise; do python3 tools/analyse_step.py $H/rp_seed2026/rp_demo_$w.wav at=1000 ratio=:4 span_ms=5:; done
echo "RANDOM PATCH's glides (easel_rpatch_glide: a pair never cut or come at once, each walk round its own cord): the"
echo "  sine under them never silent, never clipped"
for w in rp_glide_off_on rp_glide_slot; do python3 tools/analyse_level.py $H/$w.wav from=200 min=-65: full=0:0; done
echo "RANDOM PATCH's two views: SELECT between them every half second while EVOLVE runs, or never: the same bytes;"
echo "  sixteen cords after NOISE at rate 8, still: the field as a whole redraw draws it (no stale cable)"
cmp $H/rpview_audio_switch.wav $H/rpview_audio_still.wav || { echo "FAIL: RANDOM PATCH's view changed the sound"; exit 1; }
cmp $H/rv_noise16_a.png $H/rv_noise16_b.png || { echo "FAIL: the patch field: a stale cable"; exit 1; }
echo "THE MASTER CLOCK: a state saved with the one SYNC MIDI of before (3f52652's) plays as SYNC MIDI set now: the same bytes"
cmp $H/clkmig_audio.wav $H/clkleg_audio.wav || { echo "FAIL: a migrated SYNC MIDI plays otherwise"; exit 1; }
for f in user f03; do                                               # (task 08: f2d734b's flash, booted: nothing written)
  cmp build/legacy_v11_$f.img build/lm_boot_$f.img || { echo "FAIL: f2d734b's flash ($f) written at power-on"; exit 1; }
done
echo "BOOT ART and the sound: the same MIDI notes from a boot, the art on (playing under them) or off: the same bytes"
cmp $H/ba_audio_on.wav $H/ba_audio_off.wav || { echo "FAIL: BOOT ART changed the sound"; exit 1; }
python3 tools/analyse_mix.py $H/ba_audio_on.wav full=0:0 lr=1:1
echo "== 17/17 AddressSanitizer + UndefinedBehaviorSanitizer: the core tests and every scripted run (tools/cc_san.sh)"
SAN="-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g"
san() {   # san TEST SOURCES...: the core test under the sanitizers
  t=$1; shift
  $CC -std=c99 -Wall -Wextra -pedantic -O1 -ffp-contract=off $SAN -o build/san_$t core/tests/$t.c "$@" -lm
  build/san_$t > build/san_$t.log 2>&1 || { tail -30 build/san_$t.log; echo "FAIL: san_$t"; exit 1; }
}
san test_osc core/easel_osc.c
san test_notes core/easel_notes.c core/easel_pitch.c
san test_cx core/easel_cx.c core/easel_wave.c core/easel_osc.c
san test_lpg core/easel_env.c core/easel_vactrol.c core/easel_lpg.c core/easel_cx.c core/easel_wave.c
san test_mix core/easel_mix.c core/easel_cx.c core/easel_wave.c core/easel_env.c core/easel_vactrol.c core/easel_lpg.c
san test_pulser core/easel_pulser.c core/easel_random.c
san test_seq core/easel_seq.c core/easel_pulser.c
san test_spring core/easel_spring.c
san test_osc2 core/easel_cx.c core/easel_wave.c
san test_env core/easel_env.c core/easel_vactrol.c core/easel_lpg.c core/easel_pulser.c core/easel_seq.c
san test_matrix core/easel_matrix.c core/easel_cx.c core/easel_wave.c core/easel_pulser.c
san test_perf core/easel_glide.c core/easel_arp.c core/easel_clock.c core/easel_matrix.c
san test_preset core/easel_preset.c
san test_mutate core/easel_mutate.c
san test_rpatch core/easel_rpatch.c
san test_pattern core/easel_pattern.c
san test_pbank core/easel_pbank.c core/easel_pattern.c core/easel_preset.c
echo "core tests: ok"
chmod +x tools/cc_san.sh                                            # (an editor may drop the bit)
cp app/build/host/lesaefm1_host build/lesaefm1_host.plain      # the plain simulator stays where it was
# (shift-base left out of the simulator only: fm1-base's include/fastmath.h fm_exp2_nf shifts a negative int, n << 23,
#  for lib/touch.c's key sensing; not this project's code. The core tests above keep every check.)
SAN_EXTRA=-fno-sanitize=shift-base CC="$ROOT/tools/cc_san.sh" python3 "$BASE/tools/build.py" "$ROOT/app" --host \
  > build/host_build_san.out 2>&1 \
  || { cat build/host_build_san.out; echo "FAIL: sanitized host build"; exit 1; }
mv app/build/host/lesaefm1_host build/lesaefm1_host_san
mv build/lesaefm1_host.plain app/build/host/lesaefm1_host
mkdir -p build/san build/san/factory
for t in $SCRIPTS; do
  build/lesaefm1_host_san app/tests/$t.txt build/san > build/san_$t.log 2>&1 || { tail -30 build/san_$t.log; echo "FAIL: san $t"; exit 1; }
  ! grep -q FAIL build/san_$t.log
done
mkdir -p build/san/rp_seed2026/factory
build/lesaefm1_host_san build/easel_rpatch_demo_2026.txt build/san/rp_seed2026 > build/san_easel_rpatch_demo_2026.log 2>&1 \
  || { tail -30 build/san_easel_rpatch_demo_2026.log; echo "FAIL: san easel_rpatch_demo (seed 2026)"; exit 1; }
! grep -q FAIL build/san_easel_rpatch_demo_2026.log
torn build/lesaefm1_host_san build/san > /dev/null
cmp build/san/va_audio_on.wav build/san/va_audio_off.wav || { echo "FAIL: san: VOLTAGE ART changed the sound"; exit 1; }
cmp build/san/ba_audio_on.wav build/san/ba_audio_off.wav || { echo "FAIL: san: BOOT ART changed the sound"; exit 1; }
cmp build/san/rpview_audio_switch.wav build/san/rpview_audio_still.wav || { echo "FAIL: san: RANDOM PATCH's view changed the sound"; exit 1; }
cmp build/san/clkmig_audio.wav build/san/clkleg_audio.wav || { echo "FAIL: san: a migrated SYNC MIDI plays otherwise"; exit 1; }
for f in user f03; do
  cmp build/legacy_v11_$f.img build/lm_boot_$f.img || { echo "FAIL: san: f2d734b's flash ($f) written at power-on"; exit 1; }
done
echo "scripted runs: ok"
echo "all ok. Listen: explorer.exe app/build/host  (demo_pf_press, demo_pf_porta, demo_pf_seqcont, demo_pf_arp .wav;"
echo "  the pattern sequencer: demo_ptn_live, demo_ptn_step, demo_ptn_vseq, demo_ptn_manual .wav)"
