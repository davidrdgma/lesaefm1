#!/bin/sh
# Reproducible check of the EASEL prototype (no device, no flashing). Linux / WSL2 Ubuntu 24.04.
# Needs: build-essential python3 python3-pil ; fm1-base (with its bsp submodule) at ./base or $FM1_BASE.
set -eu
cd "$(dirname "$0")/.."
ROOT=$PWD; BASE="${FM1_BASE:-$ROOT/base}"; CC="${CC:-cc}"
[ -f "$BASE/tools/build.py" ] || { echo "fm1-base not found: git submodule add or set FM1_BASE=/path/to/fm1-base"; exit 2; }
mkdir -p build
echo "== 1/8 core tests (pure C99; libm only in the tests, as reference)"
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
echo "== 2/8 core has no undefined symbols (no libm, no libc calls)"
for f in easel_osc easel_notes easel_pitch easel_wave easel_env easel_vactrol easel_lpg easel_mix; do
  $CC -std=c99 -O2 -c core/$f.c -o build/$f.o
  if nm build/$f.o | grep -q " U "; then echo "FAIL: $f.o needs: $(nm build/$f.o | grep ' U ')"; exit 1; fi
done
$CC -std=c99 -O2 -c core/easel_cx.c -o build/easel_cx.o        # easel_cx calls easel_wave only
if nm build/easel_cx.o | grep " U " | grep -qv " easel_wv_"; then echo "FAIL: easel_cx.o needs: $(nm build/easel_cx.o | grep ' U ')"; exit 1; fi
echo "ok"
echo "== 3/8 host simulator (fm1-base tools/build.py --host)"
python3 "$BASE/tools/build.py" "$ROOT/app" --host
echo "== 4/8 scripted runs"
for t in easel_basic easel_keys easel_mod easel_lpg easel_lpg_demo easel_mix; do
  app/build/host/easelproto_host app/tests/$t.txt app/build/host > build/$t.log
  ! grep -q FAIL build/$t.log
  echo "$t: checks ok: $(grep -c '  ok' build/$t.log)"
done
echo "== 5/8 WAV frequencies (0 = silence)"
for x in "a220 220" "a220_after_k 220" "t1_c4 261.6256" "t2_silent 0" "t3_e4 329.6276" "t4_both_e4 329.6276" \
         "t4_back_c4 261.6256" "t5_drone_g4 391.9954" "t5_drone_after_key 261.6256" "t5_off 0" \
         "demo_clean 220" "mod_back_clean 220" "mod_off 0"; do
  set -- $x; python3 tools/analyse_wav.py app/build/host/$1.wav $2
done
echo "== 6/8 modulation spectra against a model of the core (PM, AM, fold)"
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
echo "== 7/8 low pass gate: envelope times, retrigger, modes, silence, clicks (tools/analyse_lpg.py)"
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
echo "== 8/8 the two channels and the mixer: levels, independence, clipping, clicks (analyse_mix.py, analyse_lpg.py)"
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
echo "all ok. Listen: explorer.exe app/build/host  (demo_pluck, demo_bell, demo_drone_lpg, demo_mix_ch1 / ch2 / both .wav)"
