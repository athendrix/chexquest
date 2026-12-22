#!/usr/bin/env python3
"""Turn the player's own Chex Quest files into ROM data (nothing here is redistributed).

usage: build_data.py --chex CHEX.WAD --exe CHEX.EXE [--chex2 CHEX2.WAD] [--soundfont FILE.sf2] --out ROMDIR
"""
import argparse, os, re, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import atlas, audio, bonus, cq3, decorate, geo, ipk3

MAPLUMPS = "THINGS LINEDEFS SIDEDEFS VERTEXES SEGS SSECTORS NODES SECTORS REJECT BLOCKMAP".split()
NSTATES, NMOBJ, NTEXT = 967, 137, 40

def die(m): sys.exit("build_data: " + m)

def read_wad(path): return read_wad_bytes(open(path, "rb").read(), path)
def read_wad_bytes(b, path):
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

def write_game(srv, name, maps, rest):
    """maps: each level's lumps, in play order"""
    write_wad(f"{srv}/{name}.wad", server_lumps(rest))
    for i, m in enumerate(maps): write_wad(f"{srv}/{name}_{i + 1}.wad", m)

def server_lumps(rest):
    keep = ("TEXTURE1", "TEXTURE2", "SWITCHES")
    out = [(n, d) for n, d in rest if n in keep]
    names = [n for n, _ in rest]
    a, z = names.index("F_START"), len(names) - 1 - names[::-1].index("F_END")
    out += [(n, b"") for n in names[a:z + 1]]
    return out

def write_levels(out, name, art, levels):
    """art: 0 = the game's own pictures and sounds, else the number of the game that has them"""
    b = struct.pack("<4sHH", b"CQL1", len(levels), art) + b"".join(struct.pack("<4B28s", e, m, n, s, t.encode()[:27]) for e, m, n, s, t in levels)
    for d in ("server", "assets"): open(os.path.join(out, d, name + ".lev"), "wb").write(b)

def main():
    p = argparse.ArgumentParser()
    for a in ("chex", "exe", "out"): p.add_argument("--" + a, required=True)
    p.add_argument("--chex2")
    p.add_argument("--doom", nargs="+", help="your DOOM.WAD (and SIGIL.WAD, SIGIL2.WAD): adds its level layouts, in Chex Quest's art, as a bonus quest")
    p.add_argument("--chex3", help="chex3gzd .ipk3 from Chex Quest 3 v2")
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
        write_game(srv, name, list(maps.values()), rest)
        write_levels(a.out, name, 0, [(1, i, i % 5 + 1 if i < 5 else 0, i % 5 + 1 if i < 5 else 0, "") for i in range(1, 6)])
        info, tex, flats = atlas.build(rest, f"{ast}/{name}.pics")
        print(f"{name}: {info}; {audio.build(rest, ast, name, font)}")
        for k, m in maps.items():
            n, empty = geo.build({a: b for a, b in m[1:]}, tex, flats, f"{ast}/{name}_{k[3]}.geo")
            print(f"  {k}: {n} floor pieces, {empty} without area")
    if a.chex3:
        fs = ipk3.files(a.chex3); odd = {}; maps = {}
        root = lambda want: next(b for n, b in fs.items() if "/" not in n and ipk3.stem(n) == want).decode("latin1")
        cq3.sound_names = ipk3.sounds(root("SNDINFO"))
        for n in sorted(k for k in fs if re.fullmatch(r"maps/e[123]m[1-5]\.wad", k)):
            name = n[5:9].upper(); lump = dict(l for l in read_wad_bytes(fs[n], n)); maps[name] = cq3.Map(lump, lambda t, name=name: odd.setdefault(t, set()).add(name)); maps[name].out = maps[name].lumps(name)
        if len(maps) != 15: die(f"{a.chex3}: expected 15 levels, found {len(maps)}")
        walls = {s[k].upper() for m in maps.values() for s in m.S for k in ("texturetop", "texturebottom", "texturemiddle")} | {n for m in maps.values() for n in m.names}
        floors = {s[k].upper() for m in maps.values() for s in m.C for k in ("texturefloor", "textureceiling")} | {"F_SKY1"}
        moving, switches = ipk3.moving(root("ANIMDEFS")); walls |= {n for s in switches for n in s} | {q for a in moving for q in (a[0], *a[2])}
        faces = cq3.wall_faces(next((b for n, b in fs.items() if n.startswith("acs/") and n.endswith(".acs")), b"").decode("latin1")); walls |= {t for _, t in faces.values()}
        title = ipk3.level_names(next((b for n, b in fs.items() if n in ("language.enu", "language.txt")), b"").decode("latin1"))
        if len(title) < 15: print(f"  only {len(title)} of 15 level names found")
        rest, lost = ipk3.lumps(fs, walls, floors)
        rest.append(("SWITCHES", b"".join(n.encode("latin1").ljust(8, b"\0")[:8] for s in switches for n in s)))
        for t, w in odd.items(): print(f"  not understood: {t} in {sorted(w)}")
        if lost: print("  pictures not found:", lost)
        write_game(srv, "cq3", [m.out for m in maps.values()], rest)
        names = list(maps); write_levels(a.out, "cq3", 0, [(int(n[1]), int(n[3]), i + 2 if i < 14 else 0, i + 2 if i < 14 else 0, title.get(n, "")) for i, n in enumerate(names)])
        things, extra = decorate.compile(root("DECORATE"), rules, lambda t: print("  left out:", t), faces)
        open(f"{srv}/cq3.rul", "wb").write(things)
        info, tex, flats = atlas.build(rest, f"{ast}/cq3.pics", extra, ("SKY1", "SKY2", "CJSKY3A"), moving); print(f"cq3: {info}; {audio.build(rest, ast, 'cq3', font)}")
        for i, (n, m) in enumerate(maps.items()): k, empty = geo.build_map(m, tex, flats, f"{ast}/cq3_{i + 1}.geo"); print(f"  {n}: {k} floor pieces, {empty} without area")
    if a.doom:
        rest = split(base)[1]; maps = {k: m for f in a.doom for k, m in split(read_wad(f))[0].items()}
        tex = [n for n, _ in atlas.textures(rest)]; flats = [n for n, _ in atlas.between(rest, "F_START", "F_END")]
        maps = {k: [m[0], *bonus.restyle(dict(m[1:]), tex, flats).items()] for k, m in maps.items()}
        lv = bonus.levels({k: dict(m[1:]) for k, m in maps.items()})
        if not lv: die(f"{a.doom} has no E1M1-style levels")
        write_game(srv, "cq4", [maps[f"E{e}M{m}"] for e, m, *_ in lv], rest)
        write_levels(a.out, "cq4", 1, lv)
        for i, (e, m, *_) in enumerate(lv): geo.build({x: y for x, y in maps[f"E{e}M{m}"][1:]}, tex, flats, f"{ast}/cq4_{i + 1}.geo")
        print(f"cq4: {len(lv)} bonus levels")

if __name__ == "__main__": main()
