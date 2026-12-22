#!/usr/bin/env bash
# Developer aid: what do the simulation files still need from the shim layer?
set -uo pipefail
cd "$(dirname "$0")/../engine"
O=$(mktemp -d); trap 'rm -rf "$O"' EXIT
for f in doom/*.c shim/*.c; do
  "$WASI_SDK/bin/clang" --target=wasm32-wasip1 -O2 -w -fno-common -I"${VALHALLA_SDK:-../../valhalla/guest/sdk-c}" -Iserver -I. -Ishim -Idoom -c "$f" -o "$O/$(basename "$f" .c).o" 2>"$O/$(basename "$f").err" &
done; wait
grep -hE 'error' "$O"/*.err | head -30
"$WASI_SDK/bin/llvm-nm" -u "$O"/*.o | awk '/ U /{print $2}' | sort -u > "$O/u"
"$WASI_SDK/bin/llvm-nm" --defined-only "$O"/*.o | awk 'NF==3{print $3}' | sort -u > "$O/d"
comm -23 "$O/u" "$O/d" | tr '\n' ' '
