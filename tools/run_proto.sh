#!/bin/sh
# Reproducible check of the EASEL prototype (no device, no flashing). Linux / WSL2 Ubuntu 24.04.
# Needs: build-essential python3 python3-pil ; fm1-base (with its bsp submodule) at ./base or $FM1_BASE.
set -eu
cd "$(dirname "$0")/.."
ROOT=$PWD; BASE="${FM1_BASE:-$ROOT/base}"; CC="${CC:-cc}"
[ -f "$BASE/tools/build.py" ] || { echo "fm1-base not found: git submodule add or set FM1_BASE=/path/to/fm1-base"; exit 2; }
mkdir -p build
echo "== 1/6 core tests (pure C99; libm only in the tests, as reference)"
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_osc core/tests/test_osc.c core/easel_osc.c -lm
build/test_osc
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_notes core/tests/test_notes.c core/easel_notes.c core/easel_pitch.c -lm
build/test_notes
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_cx core/tests/test_cx.c core/easel_cx.c core/easel_wave.c core/easel_osc.c -lm
build/test_cx > build/test_cx.log || { cat build/test_cx.log; echo "FAIL: test_cx"; exit 1; }   # no pipe: sh has no pipefail
tail -1 build/test_cx.log
echo "== 2/6 core has no undefined symbols (no libm, no libc calls)"
for f in easel_osc easel_notes easel_pitch easel_wave; do
  $CC -std=c99 -O2 -c core/$f.c -o build/$f.o
  if nm build/$f.o | grep -q " U "; then echo "FAIL: $f.o needs: $(nm build/$f.o | grep ' U ')"; exit 1; fi
done
$CC -std=c99 -O2 -c core/easel_cx.c -o build/easel_cx.o        # easel_cx calls easel_wave only
if nm build/easel_cx.o | grep " U " | grep -qv " easel_wv_"; then echo "FAIL: easel_cx.o needs: $(nm build/easel_cx.o | grep ' U ')"; exit 1; fi
echo "ok"
echo "== 3/6 host simulator (fm1-base tools/build.py --host)"
python3 "$BASE/tools/build.py" "$ROOT/app" --host
echo "== 4/6 scripted runs"
for t in easel_basic easel_keys easel_mod; do
  app/build/host/easelproto_host app/tests/$t.txt app/build/host > build/$t.log
  ! grep -q FAIL build/$t.log
  echo "$t: checks ok: $(grep -c '  ok' build/$t.log)"
done
echo "== 5/6 WAV frequencies (0 = silence)"
for x in "a220 220" "a220_after_k 220" "t1_c4 261.6256" "t2_silent 0" "t3_e4 329.6276" "t4_both_e4 329.6276" \
         "t4_back_c4 261.6256" "t5_drone_g4 391.9954" "t5_drone_after_key 261.6256" "t5_off 0" \
         "demo_clean 220" "mod_back_clean 220" "mod_off 0"; do
  set -- $x; python3 tools/analyse_wav.py app/build/host/$1.wav $2
done
echo "== 6/6 modulation spectra against a model of the core (PM, AM, fold)"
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
echo "all ok. Listen: explorer.exe app/build/host  (demo_clean, demo_pm, demo_fold, demo_pm_fold .wav)"
