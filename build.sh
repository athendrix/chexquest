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
  # The GPL asks for the engine's source to travel with it: all the code and the console's SDK files it is built with,
  # never game data. The ROM names it by hash and the .hall carries it inside, so there is one file to pass on.
  rm -rf build/source; mkdir -p build/source/guest
  cp -r engine tools tests build.sh manifest.toml README.md .gitignore build/source/ # the licence texts are added by `pack`
  cp -r "$VALHALLA_ROOT/guest/sdk-c" build/source/guest/
  for l in MIT APACHE ZLIB; do [[ ! -f "$VALHALLA_ROOT/guest/LICENSE-$l" ]] || cp "$VALHALLA_ROOT/guest/LICENSE-$l" build/source/guest/; done
  find build/source -name __pycache__ -prune -exec rm -rf {} +
  printf 'Simulation: Chocolate Doom 3.1.0, commit 35fb1372, https://github.com/chocolate-doom/chocolate-doom\nBuild here with: WASI_SDK=/path/to/wasi-sdk VALHALLA_ROOT=. ./build.sh\n' > build/source/UPSTREAM.txt
  if find build/source -type f | grep -iE '\.(wad|exe|hall|rune|opus|wav|pics|geo|snd|lev|rul|bin|png|sf2|ipk3|acs|wasm)$'; then echo "game data in the source folder" >&2; exit 1; fi
  VH="${VALHALLA:-$VALHALLA_ROOT/target/release/valhalla}"
  # Two parts. The base holds the engine and Chex Quest 1 to 3 and may be passed on. The Bonus Quest (cq4, levels from
  # DOOM.WAD, SIGIL ...) is a layer of its own that Valhalla only gives to family. Nothing of it may reach the base.
  rm -rf build/base build/bonus; mkdir -p build/base build/bonus/server build/bonus/assets
  cp -rl build/rom/. build/base/; rm -f build/base/server/cq4* build/base/assets/cq4*
  if find build/base -name '*cq4*' | grep .; then echo "bonus levels in the base" >&2; exit 1; fi
  "$VH" pack build/base --server build/server.wasm --client build/client.wasm --source build/source \
    --license-file LICENSES/GPL-2.0-or-later.txt --license-file LICENSES/LicenseRef-Redistributable-Chex-Quest-Freeware.txt -o build/plain.hall
  "$VH" rune bundle build/plain.hall -o build/chexquest.hall
  rm -f build/chexquest-family.hall
  if [[ -f build/rom/server/cq4.wad ]]; then
    cp -l build/rom/server/cq4* build/bonus/server/; cp -l build/rom/assets/cq4* build/bonus/assets/
    "$VH" rune build build/bonus --parent build/plain.hall --name "Chex Quest + Bonus Quest" \
      --license LicenseRef-Own-Game-Files --license-file LICENSES/LicenseRef-Own-Game-Files.txt -o build/bonus.rune
    "$VH" rune bundle build/plain.hall build/bonus.rune -o build/chexquest-family.hall
  fi
  rm -f build/plain.hall build/plain.source.rune build/bonus.rune
fi
