"""Chex Quest 3's package (a ZIP, or a folder it was unpacked to) -> a lump list like a WAD's, plus its maps."""
import os, struct, zipfile
import numpy as np
import atlas

LIMIT = 64 << 20
stem = lambda p: os.path.splitext(os.path.basename(p))[0].upper()[:8]

def files(path):
    """-> {lower-case path: bytes}. Nothing is written to disk, so odd names inside can do no harm."""
    if os.path.isdir(path):
        out = {}
        for r, _, fs in os.walk(path):
            for f in fs:
                p = os.path.join(r, f)
                if not os.path.islink(p) and os.path.getsize(p) <= LIMIT: out[os.path.relpath(p, path).replace(os.sep, "/").lower()] = open(p, "rb").read()
        return out
    with zipfile.ZipFile(path) as z:
        info = [i for i in z.infolist() if not i.is_dir()]
        if len(info) > 20000 or sum(i.file_size for i in info) > 512 << 20: raise ValueError("package too big")
        return {i.filename.lower(): z.read(i) for i in info if i.file_size <= LIMIT}

def texture_lump(entries):
    """[(name, width, height, patch number)] -> TEXTUREx"""
    head, body = struct.pack("<i", len(entries)), b""
    for i, (n, w, h, p) in enumerate(entries): head += struct.pack("<i", 4 + 4 * len(entries) + 32 * i); body += struct.pack("<8sihhihhhhhh", n.encode("latin1"), 0, w, h, 0, 1, 0, 0, p, 1, 0)
    return head + body

def lumps(fs, walls, floors):
    """walls, floors: the names the maps use; either kind may be asked for from the other's pictures"""
    root = {stem(p): b for p, b in fs.items() if "/" not in p}
    group = lambda d: {stem(p): b for p, b in sorted(fs.items()) if p.startswith(d + "/")}
    flats, sprites, patches, graphics = group("flats"), group("sprites"), group("patches"), group("graphics")
    atlas.palette = np.frombuffer(root["PLAYPAL"][:768], np.uint8).reshape(256, 3).astype(int)
    base = [("PLAYPAL", root["PLAYPAL"]), ("COLORMAP", root["COLORMAP"]), ("PNAMES", root["PNAMES"]), ("TEXTURE1", root["TEXTURE1"]), ("TEXTURE2", root["TEXTURE2"])]
    tex = dict(atlas.textures(base + list(patches.items())))
    lost = []
    for n in sorted(floors - set(flats)):
        if n in tex: flats[n] = atlas.raw(tex[n])
        elif n == "-": flats[n] = atlas.raw(np.zeros((8, 8), np.int16))
        else: lost.append(n)
    out, whole = [], []
    # a picture no map shows keeps its name and number but not its pixels: loading them all takes a noticeable moment
    runs = [(f, l) for _, l, f in atlas.ANIMS]
    shown = lambda n: n in walls or n in floors or n[:3] in ("SW1", "SW2", "SKY", "CJS") or any(len(n) == len(f) and f <= n <= l for f, l in runs)
    blank = np.zeros((8, 8), np.int16)
    tex = {n: a if shown(n) else blank for n, a in tex.items()}
    flats = {n: b if shown(n) or not b else atlas.raw(blank) for n, b in flats.items()}
    for i, (n, a) in enumerate(tex.items()): out.append((f"=T{i}", atlas.raw(a))); whole.append((n, a.shape[1], a.shape[0], i))
    for n in sorted(walls - set(tex) - {"-"}):
        if n not in flats: lost.append(n); continue
        b = flats[n]; a = atlas.patch(b)[0] if b[:4] in (b"\x89PNG", b"CQI1") else np.frombuffer(b[:4096], np.uint8).reshape(64, 64).astype(np.int16)
        out.append((f"=T{len(whole)}", atlas.raw(a))); whole.append((n, a.shape[1], a.shape[0], len(whole)))
    pn = struct.pack("<i", len(out)) + b"".join(n.encode().ljust(8, b"\0") for n, _ in out)
    keep = lambda d: [(n, b) for n, b in d.items() if b]
    return ([("PLAYPAL", root["PLAYPAL"]), ("COLORMAP", root["COLORMAP"]), ("PNAMES", pn), ("TEXTURE1", texture_lump(whole)), ("F_START", b"")] + keep(flats) + [("F_END", b""), ("S_START", b"")] + keep(sprites)
            + [("S_END", b"")] + keep(graphics) + keep(group("sounds")) + keep(group("music")) + out), lost

def moving(text):
    """ANIMDEFS -> ([(picture, tics, [pictures shown in turn])], [(switch off, switch on)])"""
    import re
    w = re.sub(r"//[^\n]*", " ", text).split(); anims, switches, i = [], [], 0
    while i < len(w):
        k = w[i].lower()
        if k in ("texture", "flat") and i + 1 < len(w):
            name, seq, tics, i = w[i + 1].upper(), [], [], i + 2; ranged = False
            while i + 1 < len(w) and w[i].lower() in ("pic", "range"):
                if w[i].lower() == "range":
                    a, b = name, w[i + 1].upper(); ranged = True
                    if a[:-1] != b[:-1]: break
                    seq = [a[:-1] + chr(c) for c in range(ord(a[-1]), ord(b[-1]) + 1)]
                else: seq.append(w[i + 1].upper())
                i += 2
                if i < len(w) and w[i].lower() == "tics": tics.append(float(w[i + 1])); i += 2
                elif i < len(w) and w[i].lower() == "rand": tics.append((float(w[i + 1]) + float(w[i + 2])) / 2); i += 3  # a random wait becomes its middle
                if i < len(w) and w[i].lower() == "allowdecals": i += 1
            if seq and tics:
                t = max(1, round(sum(tics) / len(tics)))
                for j in range(len(seq) if ranged else 1): anims.append((seq[j] if ranged else name, t, seq[j:] + seq[:j] if ranged else seq))
        elif k == "switch" and i + 4 < len(w) and w[i + 2].lower() == "on" and w[i + 3].lower() == "pic": switches.append((w[i + 1].upper(), w[i + 4].upper())); i += 5
        else: i += 1
    return anims, switches

def level_names(text):
    """the package's own level names, without a leading "E1M1:" """
    import re
    return {m[1].upper(): re.sub(r"^E\dM\d\s*:\s*", "", m[2]) for m in re.finditer(r'HUSTR_(E\dM\d)\s*=\s*"([^"]*)"', text, re.I)}

def sounds(text):
    """SNDINFO: logical name -> the sound's lump without its DS or DP"""
    import re
    out = {m[1].lower(): m[2].lower()[2:] for m in re.finditer(r"^\s*([\w/]+)\s*=?\s*(d[sp]\w+)\s*$", re.sub(r"//[^\n]*", "", text), re.I | re.M)}
    out.setdefault("menu/backup", "swtchx"); out.setdefault("menu/clear", "swtchx"); return out
