"""Pack a WAD's textures, flats, sprites and pictures into 8-bit atlas pages, plus the
tables the client indexes them with. Picture numbers match the server's numbering."""
import re, struct
import numpy as np

PAGE = 2048
ANIMS = [  # Doom's own animation ranges (p_spec.c): is texture, last, first
    (0, "NUKAGE3", "NUKAGE1"), (0, "FWATER4", "FWATER1"), (0, "SWATER4", "SWATER1"), (0, "LAVA4", "LAVA1"), (0, "BLOOD3", "BLOOD1"),
    (0, "RROCK08", "RROCK05"), (0, "SLIME04", "SLIME01"), (0, "SLIME08", "SLIME05"), (0, "SLIME12", "SLIME09"),
    (1, "BLODGR4", "BLODGR1"), (1, "SLADRIP3", "SLADRIP1"), (1, "BLODRIP4", "BLODRIP1"), (1, "FIREWALL", "FIREWALA"), (1, "GSTFONT3", "GSTFONT1"),
    (1, "FIRELAVA", "FIRELAV3"), (1, "FIREMAG3", "FIREMAG1"), (1, "FIREBLU2", "FIREBLU1"), (1, "ROCKRED3", "ROCKRED1"), (1, "BFALL4", "BFALL1"),
    (1, "SFALL4", "SFALL1"), (1, "WFALL4", "WFALL1"), (1, "DBRAIN4", "DBRAIN1")]

_match = {}
def match_palette(rgb, pal):
    """nearest palette entries; pal: 256 x 3 ints"""
    key = pal.tobytes()
    if key not in _match: _match[key] = {}
    memo = _match[key]; flat = rgb.reshape(-1, 3).astype(np.int32); codes = flat[:, 0] << 16 | flat[:, 1] << 8 | flat[:, 2]
    u, inv = np.unique(codes, return_inverse=True); todo = [c for c in u.tolist() if c not in memo]
    for i in range(0, len(todo), 1024):
        c = np.array(todo[i:i + 1024]); q = np.stack([c >> 16, c >> 8 & 255, c & 255], 1)
        d = (((q[:, None] - pal[None]) ** 2) * np.array([3, 5, 2])).sum(2).argmin(1)
        memo.update(zip(c.tolist(), d.tolist()))
    return np.array([memo[c] for c in u.tolist()], np.int16)[inv].reshape(rgb.shape[:2])

palette = None  # PNG pictures are matched to this one
def png(b):
    import io
    from PIL import Image
    left = top = 0; at = 8
    while at + 8 <= len(b):
        n, kind = struct.unpack_from(">I4s", b, at)
        if kind == b"grAb" and n == 8: left, top = struct.unpack_from(">ii", b, at + 8)
        if kind in (b"IDAT", b"IEND"): break
        at += 12 + n
    im = Image.open(io.BytesIO(b), formats=["PNG"])
    if im.width > 2048 or im.height > 2048: raise ValueError("picture too big")
    a = np.asarray(im.convert("RGBA")); out = match_palette(a[..., :3], palette)
    return np.where(a[..., 3] < 128, -1, out).astype(np.int16), max(-999, min(999, left)), max(-999, min(999, top))
def raw(a): return struct.pack("<4sHH", b"CQI1", a.shape[1], a.shape[0]) + a.astype("<i2").tobytes()

def patch(b):
    """Doom picture, PNG or raw() -> (index array, left, top) with -1 for see-through"""
    if b[:4] == b"\x89PNG": return png(b)
    if b[:4] == b"CQI1": w, h = struct.unpack_from("<HH", b, 4); return np.frombuffer(b, "<i2", w * h, 8).reshape(h, w), 0, 0
    w, h, left, top = struct.unpack_from("<HHhh", b, 0)
    if not (0 < w <= 2048 and 0 < h <= 2048) or 8 + 4 * w > len(b): raise ValueError("not a picture")
    a = np.full((h, w), -1, np.int16)
    for x in range(w):
        o, = struct.unpack_from("<I", b, 8 + 4 * x)
        while True:
            if o >= len(b): raise ValueError("damaged picture")
            y = b[o]
            if y == 255: break
            n = b[o + 1]
            if o + 3 + n > len(b): raise ValueError("damaged picture")
            m = max(0, min(n, h - y))
            a[y:y + m, x] = np.frombuffer(b, np.uint8, m, o + 3)
            o += n + 4
    return a, left, top

def textures(lumps):
    """-> [(name, array)] in the server's order"""
    d = {}
    for n, b in lumps: d[n] = b
    pn = d["PNAMES"]; names = [pn[4 + 8 * i:12 + 8 * i].split(b"\0")[0].decode("latin1").upper() for i in range(struct.unpack_from("<i", pn)[0])]
    cache, out = {}, []
    for t in ("TEXTURE1", "TEXTURE2"):
        b = d.get(t)
        if not b: continue
        for i in range(struct.unpack_from("<i", b)[0]):
            o, = struct.unpack_from("<i", b, 4 + 4 * i)
            name = b[o:o + 8].split(b"\0")[0].decode("latin1").upper()
            w, h = struct.unpack_from("<hh", b, o + 12); np_, = struct.unpack_from("<h", b, o + 20)
            a = np.full((h, w), -1, np.int16)
            for k in range(np_):
                x, y, p = struct.unpack_from("<hhh", b, o + 22 + 10 * k)
                pname = names[p]
                if pname not in cache:
                    try: cache[pname] = patch(d[pname])[0]
                    except (KeyError, ValueError): cache[pname] = None
                src = cache[pname]
                if src is None: continue
                x0, y0, x1, y1 = max(0, x), max(0, y), min(w, x + src.shape[1]), min(h, y + src.shape[0])
                if x0 >= x1 or y0 >= y1: continue
                s = src[y0 - y:y1 - y, x0 - x:x1 - x]; dst = a[y0:y1, x0:x1]
                dst[s >= 0] = s[s >= 0]
            out.append((name, a))
    return out

def between(lumps, start, end):
    names = [n for n, _ in lumps]
    a, z = names.index(start), len(names) - 1 - names[::-1].index(end)
    return lumps[a:z + 1]

def sprite_names():
    import os
    src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../engine/doom/info.c")).read()
    body = src[src.index("sprnames[] = {"):]; body = body[:body.index("}")]
    return re.findall(r'"(\w{4})"', body)

class Pack:
    """Shelf packer. Entry: page, x, y, w, h, left, top"""
    def __init__(self): self.pics, self.seen = [], {}
    def add(self, a, left=0, top=0):
        key = (a.shape, a.tobytes())
        if key not in self.seen: self.seen[key] = [a, None]
        self.pics.append((self.seen[key], left, top)); return len(self.pics) - 1
    def finish(self, hole):
        pages, shelf = [], None
        for e in sorted(self.seen.values(), key=lambda e: (-e[0].shape[0], -e[0].shape[1])):
            h, w = e[0].shape
            if w > PAGE or h > PAGE: raise ValueError("picture too big")
            if shelf is None or shelf[1] + w > PAGE:
                y = shelf[2] + shelf[3] if shelf else PAGE
                if y + h > PAGE: pages.append(np.full((PAGE, PAGE), hole, np.uint8)); y = 0
                shelf = [len(pages) - 1, 0, y, h]
            p, x, y, _ = shelf
            a = e[0]; pages[p][y:y + h, x:x + w] = np.where(a < 0, hole, a).astype(np.uint8)
            e[1] = (p, x, y, w, h); shelf[1] += w
        used = max(e[1][2] + e[1][4] for e in self.seen.values() if e[1][0] == len(pages) - 1)
        return pages, used, [(*e[1], l, t) for e, l, t in self.pics]

def build(lumps, path, extra=(), skies=("SKY1",), moving=()):
    """extra: more sprite names; skies: one per episode; moving: [(picture, tics, [pictures shown in turn])]"""
    d = {}
    for n, b in lumps: d[n] = b
    global palette
    palette = pal = np.frombuffer(d["PLAYPAL"][:768], np.uint8).reshape(256, 3).astype(int)
    cmap = np.frombuffer(d["COLORMAP"][:34 * 256], np.uint8).reshape(34, 256)
    # one palette entry has to mean "see-through": give up the one with the closest twin
    dist = ((pal[:, None] - pal[None]) ** 2).sum(2) + np.eye(256, dtype=int) * 10 ** 9
    hole = int(np.unravel_index(dist.argmin(), dist.shape)[1]); twin = int(dist[hole].argmin())
    fix = lambda a: np.where(a == hole, twin, a).astype(np.int16)
    # the 32 light levels keep their true colour (the old table fades blue to grey, and the keys are told apart by colour);
    # the two after them are special effects and stay as they are
    lut = pal[cmap]; lut[:32] = (pal[None] * (32 - np.arange(32))[:, None, None] + 16) // 32; lut = lut.astype(np.uint8)
    pk = Pack()
    tex = textures(lumps); tnames = [n for n, _ in tex]
    ntex = len(tex)
    for _, a in tex: pk.add(fix(a))
    flats = between(lumps, "F_START", "F_END"); fnames = [n for n, _ in flats]
    for n, b in flats:
        if b[:4] in (b"\x89PNG", b"CQI1"): pk.add(fix(patch(b)[0])); continue
        pk.add(fix(np.frombuffer(b[:4096], np.uint8).reshape(64, 64).astype(np.int16)) if len(b) >= 4096 else np.zeros((1, 1), np.int16))
    # sprites: [sprite][frame][rotation 0..7] -> picture, sign = mirrored
    frames = {}
    for n, b in between(lumps, "S_START", "S_END"):
        if len(n) < 6 or not b: continue
        try: a, l, t = patch(b)
        except (ValueError, struct.error, IndexError): continue
        i = pk.add(fix(a), l, t)
        for k in (4, 6):
            if k + 1 >= len(n): break
            f, r = ord(n[k]) - 65, ord(n[k + 1]) - 48
            if not (0 <= f < 29 and 0 <= r <= 8): continue
            for rot in (range(8) if r == 0 else [r - 1]): frames[(n[:4], f, rot)] = (i + 1) * (-1 if k == 6 else 1)
    names = sprite_names() + list(extra); index, table = [], []
    for s in names:
        fr = [f for (q, f, _) in frames if q == s]; count = max(fr) + 1 if fr else 0
        index.append((len(table) // 8, count))
        for f in range(count): table += [frames.get((s, f, r), 0) for r in range(8)]
    # named pictures for the status bar, menus and screens
    pics = []
    # not VICTORY2, END*, PFUB*, INTERPIC, WIMAP1/2: the CD left Doom's own gory art under those names
    keep = re.compile(r"(ST(BAR|T|KEYS|CFN|F|ARMS|G|YS)|M_|WI(?!MAP[12]|A[12])|TITLEPIC$|CREDIT$|HELP1$)")
    pics.append(("PALETTE", pk.add(fix(np.arange(256, dtype=np.int16).reshape(1, 256)))))
    for n, b in d.items():
        if not keep.match(n) or n in ("ENDOOM",) or n in fnames: continue
        try: a, l, t = patch(b)
        except (ValueError, struct.error, IndexError): continue
        pics.append((n, pk.add(fix(a), l, t)))
    pics.sort()
    pages, used, entries = pk.finish(hole)
    anims = []
    for istex, last, first in ANIMS:
        ns, base = (tnames, 0) if istex else (fnames, ntex)
        if first in ns and last in ns and ns.index(last) > ns.index(first):
            a, n = ns.index(first), ns.index(last) - ns.index(first) + 1
            for k in range(n): anims.append((base + a + k, 8, [base + a + (k + j) % n for j in range(n)]))
    place = {**{n: ntex + i for i, n in reversed(list(enumerate(fnames)))}, **{n: i for i, n in reversed(list(enumerate(tnames)))}}
    for n, tics, seq in moving:
        if n in place and all(q in place for q in seq): anims = [a for a in anims if a[0] != place[n]] + [(place[n], tics, [place[q] for q in seq])]
        else: print("  moving picture not found:", n)
    order = [q for a in anims for q in a[2]]
    sky = [tnames.index(n) for n in skies]; sky += [sky[0]] * (3 - len(sky)); skyflat = ntex + fnames.index("F_SKY1")
    out = bytearray(struct.pack("<4s15i", b"CQA2", PAGE, len(pages), used, len(entries), ntex + 1, len(flats), len(index)  # + 1: the server counts from the lump after F_START
        , len(table), len(pics), len(anims), sky[0], skyflat, hole, sky[1] | sky[2] << 16, len(order)))
    out += b"".join(struct.pack("<8h", *e, 0) for e in entries)
    out += b"".join(struct.pack("<2i", *i) for i in index) + struct.pack(f"<{len(table)}h", *table) + b"\0" * (len(table) % 2 * 2)
    out += b"".join(struct.pack("<8si", n.encode("latin1"), i) for n, i in pics)
    at = 0
    for q, tics, seq in anims: out += struct.pack("<4i", q, tics, len(seq), at); at += len(seq)
    out += struct.pack(f"<{len(order)}i", *order) + lut.tobytes()
    out += b"\0" * (-len(out) % 4096)
    for i, p in enumerate(pages): out += p[:used if i == len(pages) - 1 else PAGE].tobytes()
    open(path, "wb").write(out)
    return f"{len(entries)} pictures on {len(pages)} pages ({used} rows of the last), {len(out) >> 10} KB", tnames, fnames
