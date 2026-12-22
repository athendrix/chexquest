#!/usr/bin/env bash
# Build the engine (and, with DATA set, a playable ROM from your own files). See README.md.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; cd "$HERE"
VALHALLA_ROOT="${VALHALLA_ROOT:-$HERE/../valhalla}"
WASI_SDK="${WASI_SDK:-$HERE/../deps/wasi-sdk}"
mkdir -p build/obj
CF=(--target=wasm32-wasip1 -O2 -g0 -std=gnu11 -fno-common -fno-strict-aliasing -fwrapv -I"$VALHALLA_ROOT/guest/sdk-c" -Iengine/server -Iengine/shim -Iengine/doom)
pids=(); objs=()
for f in engine/doom/*.c engine/shim/*.c engine/server/*.c; do
  o="build/obj/$(basename "$f" .c).o"; objs+=("$o"); w=(-w); [[ $f == engine/doom/* ]] || w=(-Wall -Wextra -Wno-unused-parameter)
  "$WASI_SDK/bin/clang" "${CF[@]}" "${w[@]}" -c "$f" -o "$o" & pids+=($!)
done
for p in "${pids[@]}"; do wait "$p"; done
"$WASI_SDK/bin/clang" --target=wasm32-wasip1 -O2 -mexec-model=reactor -Wl,--strip-debug -Wl,-z,stack-size=262144 "${objs[@]}" -o build/server.wasm
"$WASI_SDK/bin/clang" "${CF[@]}" -Wall -Wextra -msimd128 -ffp-contract=off -mexec-model=reactor -Wl,--strip-debug -Wl,-z,stack-size=262144 engine/client/*.c "$VALHALLA_ROOT/guest/sdk-c/valhalla_webgpu.c" -lm -o build/client.wasm
ls -l build/*.wasm
if [[ -d build/rom/server ]]; then
  cp manifest.toml build/rom/
  # the GPL asks for the engine's source to travel with it: code only, never game data
  rm -rf build/source; mkdir -p build/source; cp -r engine tools build.sh manifest.toml COPYING.md build/source/
  "${VALHALLA:-$VALHALLA_ROOT/target/release/valhalla}" pack build/rom --server build/server.wasm --client build/client.wasm --source build/source --license-file COPYING.md -o build/chexquest.hall
fi
