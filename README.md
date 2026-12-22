# Chex Quest for Valhalla

A Valhalla session ROM that plays the Chex Quest games from **your own files**, with drop-in
co-op for up to four players. The engine is Chocolate Doom's simulation (GPL-2.0-or-later) split into a
headless, deterministic server and one client per seat.

**No game data is in this repository**, and none may be added: levels, art, sound, rule tables and
message text are all read from your files at build time (`.gitignore` blocks the usual names).

## Status

| part | state |
|---|---|
| Server: levels, monsters, items, co-op, drop-in and drop-out | works for Chex Quest 1 and 2 (ten levels) |
| Rollback netplay | in sync over a simulated 40 ms, 3% loss link |
| Client | **development map view only**: no 3D view, sound, menus or status bar yet |
| Twin-stick controls | movement, turning, fire, use and weapon switch reach the server; the pitch is stored but does not aim yet |
| Chex Quest 3 (v2.0, GZDoom) | not started: needs UDMF, scripts, slopes, 3D floors and polyobjects |

## Build

Needs wasi-sdk 25+ and a Valhalla checkout with its CLI built.

```bash
python3 tools/build_data.py --chex CHEX.WAD --exe CHEX.EXE --chex2 CHEX2.WAD --out build/rom
WASI_SDK=/path/to/wasi-sdk VALHALLA_ROOT=../valhalla ./build.sh     # build/chexquest.hall
```

Both games' files are on the Chex Quest CD and in the Chex Quest 2 install. `build/chexquest.hall` contains your
game data: keep it to yourself.

## Test

```bash
valhalla run build/chexquest.hall --players 4 --set quick_start=1 --demo --frames 3000
valhalla check build/chexquest.hall
```

`quick_start=1` (or 2) skips the title. Without it a run idles on the title screen and proves nothing.
`valhalla play` ticks at 60 Hz whatever the manifest says; the launcher uses the ROM's 35 Hz.

## Layout

| path | what |
|---|---|
| `engine/doom` | simulation files from Chocolate Doom 3.1.0 (`35fb1372`); edits are marked `Valhalla:` |
| `engine/shim` | memory, WAD and texture-name services the simulation expects |
| `engine/server` | game flow, seats, input, views, rule tables |
| `engine/client` | the client (one per seat) |
| `engine/shared.h` | commands and views, server to client and back |
| `tools/build_data.py` | your files to ROM data |

## Notes

- The simulation runs at 35 ticks a second, Doom's own rate.
- `CHEX.EXE` differs from Doom in its tables as well as its text (some monsters only attack up close, for
  example), so the build reads both from it instead of using a patch file.
- Level memory was measured at 217 to 867 KB; the arena is 3 MB because rollback snapshots all of it.
