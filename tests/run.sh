#!/usr/bin/env bash
# Stress the server natively (32-bit, like wasm) with sanitizers. Needs gcc with -m32 and build/rom.
# usage: tests/run.sh [TICKS] [SEEDS]
set -euo pipefail
cd "$(dirname "$0")/.."
T="${1:-20000}"; N="${2:-8}"; mkdir -p build/test; pids=(); objs=()
for f in engine/doom/*.c engine/shim/*.c engine/server/*.c tests/stress.c; do
  o="build/test/$(basename "$f" .c).o"; objs+=("$o")
  gcc -m32 -O1 -g -std=gnu11 -w -fno-common -fno-strict-aliasing -fwrapv -fsanitize=address,bounds -DCQ_NATIVE_TEST \
    -Itests/inc -Iengine/server -Iengine/shim -Iengine/doom -c "$f" -o "$o" & pids+=($!)
done
for p in "${pids[@]}"; do wait "$p"; done
gcc -m32 -fsanitize=address,bounds "${objs[@]}" -o build/test/stress -lm -rdynamic
export ASAN_OPTIONS=detect_leaks=0; pids=(); bad=0
for s in $(seq "$N"); do build/test/stress build/rom "$s" "$T" > "build/test/$s.log" 2>&1 & pids+=($!); done
for i in "${!pids[@]}"; do wait "${pids[$i]}" || { bad=1; echo "seed $((i + 1)) FAILED"; }; done
grep -h '^seed' build/test/*.log || true
exit $bad
