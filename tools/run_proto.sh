#!/bin/sh
# Reproducible check of the EASEL prototype (no device, no flashing). Linux / WSL2 Ubuntu 24.04.
# Needs: build-essential python3 python3-pil ; fm1-base (with its bsp submodule) at ./base or $FM1_BASE.
set -eu
cd "$(dirname "$0")/.."
ROOT=$PWD; BASE="${FM1_BASE:-$ROOT/base}"; CC="${CC:-cc}"
[ -f "$BASE/tools/build.py" ] || { echo "fm1-base not found: git submodule add or set FM1_BASE=/path/to/fm1-base"; exit 2; }
mkdir -p build
echo "== 1/5 core tests (pure C99; libm only in the tests, as reference)"
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_osc core/tests/test_osc.c core/easel_osc.c -lm
build/test_osc
$CC -std=c99 -Wall -Wextra -pedantic -O2 -ffp-contract=off -o build/test_notes core/tests/test_notes.c core/easel_notes.c core/easel_pitch.c -lm
build/test_notes
echo "== 2/5 core has no undefined symbols (no libm, no libc calls)"
for f in easel_osc easel_notes easel_pitch; do
  $CC -std=c99 -O2 -c core/$f.c -o build/$f.o
  if nm build/$f.o | grep -q " U "; then echo "FAIL: $f.o needs: $(nm build/$f.o | grep ' U ')"; exit 1; fi
done; echo "ok"
echo "== 3/5 host simulator (fm1-base tools/build.py --host)"
python3 "$BASE/tools/build.py" "$ROOT/app" --host
echo "== 4/5 scripted runs"
for t in easel_basic easel_keys; do
  app/build/host/easelproto_host app/tests/$t.txt app/build/host > build/$t.log
  ! grep -q FAIL build/$t.log
  echo "$t: checks ok: $(grep -c '  ok' build/$t.log)"
done
echo "== 5/5 WAV frequencies (0 = silence)"
for x in "a220 220" "a220_after_k 220" "t1_c4 261.6256" "t2_silent 0" "t3_e4 329.6276" "t4_both_e4 329.6276" \
         "t4_back_c4 261.6256" "t5_drone_g4 391.9954" "t5_drone_after_key 261.6256" "t5_off 0"; do
  set -- $x; python3 tools/analyse_wav.py app/build/host/$1.wav $2
done
echo "all ok. Listen: explorer.exe app/build/host  (open t4_back_c4.wav etc.)"
