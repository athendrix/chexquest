#!/usr/bin/env python3
"""Turn the player's own Chex Quest files into ROM data (nothing here is redistributed).

usage: build_data.py --chex CHEX.WAD --exe CHEX.EXE [--chex2 CHEX2.WAD] [--soundfont FILE.sf2] --out ROMDIR
"""
import argparse, os, re, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import atlas, audio, geo

MAPLUMPS = "THINGS LINEDEFS SIDEDEFS VERTEXES SEGS SSECTORS NODES SECTORS REJECT BLOCKMAP".split()
NSTATES, NMOBJ, NTEXT = 967, 137, 40

def die(m): sys.exit("build_data: " + m)

def read_wad(path):
    b = open(path, "rb").read()
    if b[:4] not in (b"IWAD", b"PWAD"): die(f"{path} is not a WAD")
    n, at = struct.unpack_from("<ii", b, 4)
    if n < 0 or at < 0 or at + 16 * n > len(b): die(f"{path}: damaged directory")
    out = []
    for i in range(n):
        pos, size, name = struct.unpack_from("<ii8s", b, at + 16 * i)
        if size and (pos < 0 or size < 0 or pos + size > len(b)): die(f"{path}: damaged lump {i}")
        out.append((name.split(b"\0")[0].decode("latin1").upper(), b[pos:pos + size] if size else b""))
    return out

def write_wad(path, lumps):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    body, d = bytearray(b"\0" * 12), bytearray()
    for name, data in lumps:
        d += struct.pack("<ii8s", len(body), len(data), name.encode("latin1")); body += data
        body += b"\0" * (-len(body) % 4)
    body[:12] = struct.pack("<4sii", b"PWAD", len(lumps), len(body))
    open(path, "wb").write(body + d)

def split(lumps):
    """-> ({map: [lumps]}, [everything else])"""
    maps, rest, i = {}, [], 0
    while i < len(lumps):
        if re.fullmatch(r"E\dM\d", lumps[i][0]) and i + 10 < len(lumps) and lumps[i + 1][0] == "THINGS":
            maps[lumps[i][0]] = lumps[i:i + 11]; i += 11
        else: rest.append(lumps[i]); i += 1
    return maps, rest

def overlay(base, patch):
    """Doom's -file rule: a later lump of the same name wins, except that sprites and
    flats are looked up between their markers, so replace those in place."""
    new = {n: d for n, d in patch}
    out = [(n, new.pop(n)) if n in new and new[n] else (n, d) for n, d in base]
    return out + [(n, d) for n, d in patch if n in new and d]

def exe_tables(exe):
    b = open(exe, "rb").read()
    i32 = lambda o: struct.unpack_from("<i", b, o)[0]
    # the first states (sprite, frame, tics), which no version of the game changes
    head = [(0, 0, -1), (1, 4, 0), (2, 0, 1)]
    probe = lambda o: all(tuple(i32(o + 28 * k + 4 * j) for j in range(3)) == h for k, h in enumerate(head))
    st = None
    for m in re.finditer(re.escape(struct.pack("<iii", *head[1])), b):
        o = m.start() - 28
        if o < 0 or o + 28 * NSTATES > len(b): continue
        rows = [(i32(o + 28 * k), i32(o + 28 * k + 16)) for k in range(NSTATES)]
        if all(0 <= s < 138 and 0 <= n < NSTATES for s, n in rows) and probe(o): st = o; break
    if st is None: die("did not find the state table in the executable: is this CHEX.EXE from the CD?")
    mo = None
    for o in range(st, min(len(b) - 92 * NMOBJ, st + 28 * NSTATES + 65536), 4):
        if i32(o) == -1 and i32(o + 8) == 100 and i32(o + 92) == 3004 and i32(o + 184) == 9: mo = o; break
    if mo is None: die("did not find the thing table in the executable")
    rules = struct.pack("<iii", 0x31525143, NSTATES, NMOBJ)
    for k in range(NSTATES): rules += b"".join(b[st + 28 * k + j:st + 28 * k + j + 4] for j in (0, 4, 8, 16, 20, 24))
    rules += b[mo:mo + 92 * NMOBJ]
    # messages: NUL-terminated, 4-byte aligned, in source order from the first key message
    first = b.find(b"You need a blue key to act")
    if first < 0: die("did not find the messages in the executable")
    texts, o = [], first
    while len(texts) < NTEXT and o < first + 8192:
        e = b.index(b"\0", o); s = b[o:e]
        if re.match(rb"(You |Picked |Super|Mega|Invuln|Berserk|Partial|Slime|Computer|Light )", s): texts.append(s)
        o = e + 1; o += (first - o) % 4
    if len(texts) != NTEXT: die(f"found {len(texts)} of {NTEXT} messages in the executable")
    return rules, b"".join(t[:63].ljust(64, b"\0") for t in texts)

def server_lumps(maps, rest):
    keep = ("TEXTURE1", "TEXTURE2")
    out = [(n, d) for n, d in rest if n in keep]
    names = [n for n, _ in rest]
    a, z = names.index("F_START"), len(names) - 1 - names[::-1].index("F_END")
    out += [(n, b"") for n in names[a:z + 1]]
    for m in maps: out += maps[m]
    return out

def main():
    p = argparse.ArgumentParser()
    for a in ("chex", "exe", "out"): p.add_argument("--" + a, required=True)
    p.add_argument("--chex2")
    p.add_argument("--soundfont", help="an .sf2 file; chex3gzd.sf2 from Chex Quest 3 fits best")
    a = p.parse_args()
    rules, text = exe_tables(a.exe)
    font = audio.usable_font(a.soundfont)
    srv, ast = os.path.join(a.out, "server"), os.path.join(a.out, "assets")
    os.makedirs(srv, exist_ok=True)
    open(os.path.join(srv, "rules.bin"), "wb").write(rules)
    open(os.path.join(srv, "text.bin"), "wb").write(text)
    base = read_wad(a.chex)
    games = [("cq1", base)] + ([("cq2", overlay(split(base)[1], split(read_wad(a.chex2))[1]) + [l for m in split(read_wad(a.chex2))[0].values() for l in m])] if a.chex2 else [])
    for name, lumps in games:
        maps, rest = split(lumps)
        maps = {m: maps[m] for m in sorted(maps) if re.fullmatch(r"E1M[1-5]", m)}  # the rest are Doom's, left on the CD
        if len(maps) != 5: die(f"{name}: expected levels E1M1 to E1M5, found {list(maps)}")
        write_wad(f"{srv}/{name}.wad", server_lumps(maps, rest))
        info, tex, flats = atlas.build(rest, f"{ast}/{name}.pics")
        print(f"{name}: {info}; {audio.build(rest, ast, name, font)}")
        for k, m in maps.items():
            n, empty = geo.build({a: b for a, b in m[1:]}, tex, flats, f"{ast}/{name}_{k[3]}.geo")
            print(f"  {k}: {n} floor pieces, {empty} without area")

main()
