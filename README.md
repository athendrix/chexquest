# Chex Quest for Valhalla

A Valhalla session ROM that plays the Chex Quest games from **your own files**, with drop-in
co-op for up to four players. The engine is Chocolate Doom's simulation (GPL-2.0-or-later) split into a
headless, deterministic server and one client per seat.

**No game data is in this repository**, and none may be added: levels, art, sound, rule tables and
message text are all read from your files at build time (`.gitignore` blocks the usual names).

## Status

| part | state |
|---|---|
| Chex Quest 1 and 2 | all ten levels; finishing one leads into the next game |
| Chex Quest 3 (v2.0, GZDoom) | all 15 levels, with slopes, stacked floors, scripted and sliding doors, conveyors, scripted sounds, their own creatures and boss endings. Not done: sky portals (a few distant views), coloured fog and tints, one particle fountain |
| Bonus Quest | level layouts from your own DOOM.WAD, SIGIL and SIGIL II in Chex Quest's art, up to 54 levels. Only started from the title, never by finishing another game. **Look through them before children play** |
| Drawing | WebGPU, with a CPU fallback; adaptive resolution; split-screen |
| Sound | effects, and music when a soundfont is given |
| Co-op | up to four, joining and leaving at any time; players can't hurt or block each other unless the setting says so |

Nobody has yet played it from start to finish: testing so far is automatic, plus screenshots.
It has not been run on a handheld or with a real controller.

## Controls

| control | does |
|---|---|
| left stick | move; click to sprint |
| right stick | look; click to level the view |
| R2 | zorch |
| L2 | steady aim |
| A or X | open doors, press switches |
| Y, R1 or right / L1 or left | next / previous zorcher |
| Select or up | map |
| Start | menu |

## Build

Needs wasi-sdk 25+, a Valhalla checkout with its CLI built, and Python 3 with NumPy. Music also needs
`fluidsynth` and `ffmpeg`.

```bash
python3 tools/build_data.py --chex CHEX.WAD --exe CHEX.EXE --chex2 CHEX2.WAD --chex3 chex3gzd.ipk3 \
  --doom DOOM.WAD SIGIL.WAD SIGIL2.WAD --soundfont chex3gzd.sf2 --out build/rom
```

```bash
WASI_SDK=/path/to/wasi-sdk VALHALLA_ROOT=../valhalla ./build.sh
```

Only `--chex`, `--exe` and `--out` are required; leave out what you don't have.

## Licence and sharing

| file | holds | may be shared |
|---|---|---|
| `build/chexquest.hall` | engine, its source, Chex Quest 1 to 3 | yes, free of charge: the games are treated as freeware |
| `build/chexquest-family.hall` | the same, plus the Bonus Quest from your DOOM.WAD, SIGIL and SIGIL II | **family only** |

The code is GPL-2.0-or-later, and both files carry its complete source: get it out with
`valhalla rune source build/chexquest.hall -o DIR`. The game files are not GPL. The Bonus Quest is a layer of its own,
marked closed, so Valhalla offers the base to anyone but gives the Bonus Quest only to family.

## Test

```bash
tests/run.sh 6000 6
```

```bash
valhalla check build/chexquest.hall
```

`tests/run.sh` runs the server natively under sanitizers (needs 32-bit gcc): random players joining, leaving and
sending nonsense, then a sweep that wakes and zorches everything in each Chex Quest level and beats every scripted
boss and the sliding doors. To look at one level, use `valhalla run` with `--set quick_start=3 --set quick_level=6`.

When an online guest's program quits without saying goodbye, the host pauses for about ten seconds until the console
gives up on the connection. Valhalla's own minimal example does the same, so it isn't fixed here.

## Layout

| path | what |
|---|---|
| `engine/doom` | simulation files from Chocolate Doom 3.1.0 (`35fb1372`); edits are marked `Valhalla:` |
| `engine/shim` | memory, WAD and texture-name services the simulation expects |
| `engine/server` | game flow, seats, input, views, rule tables |
| `engine/client` | the client (one per seat) |
| `engine/shared.h` | commands and views, server to client and back |
| `tools/build_data.py` | your files to ROM data; the other scripts there each handle one kind |
| `tests` | the native stress test |

## Notes

- The simulation runs at 35 ticks a second, Doom's own rate.
- `CHEX.EXE` differs from Doom in its tables as well as its text (some monsters only attack up close, for
  example), so the build reads both from it instead of using a patch file.
- Level memory was measured at 217 to 867 KB; the arena is 3 MB because rollback snapshots all of it.
