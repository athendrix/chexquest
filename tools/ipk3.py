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
    for i, (n, a) in enumerate(tex.items()): out.append((f"=T{i}", atlas.raw(a))); whole.append((n, a.shape[1], a.shape[0], i))
    for n in sorted(walls - set(tex) - {"-"}):
        if n not in flats: lost.append(n); continue
        b = flats[n]; a = atlas.patch(b)[0] if b[:4] in (b"\x89PNG", b"CQI1") else np.frombuffer(b[:4096], np.uint8).reshape(64, 64).astype(np.int16)
        out.append((f"=T{len(whole)}", atlas.raw(a))); whole.append((n, a.shape[1], a.shape[0], len(whole)))
    pn = struct.pack("<i", len(out)) + b"".join(n.encode().ljust(8, b"\0") for n, _ in out)
    keep = lambda d: [(n, b) for n, b in d.items() if b]
    return ([("PLAYPAL", root["PLAYPAL"]), ("COLORMAP", root["COLORMAP"]), ("PNAMES", pn), ("TEXTURE1", texture_lump(whole)), ("F_START", b"")] + keep(flats) + [("F_END", b""), ("S_START", b"")] + keep(sprites)
            + [("S_END", b"")] + keep(graphics) + keep(group("sounds")) + keep(group("music")) + out), lost
