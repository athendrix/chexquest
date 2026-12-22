"""Read a GZDoom-style map (UDMF text with extended nodes, or Hexen binary) into plain lists.

The files are the player's own but still untrusted: every count and index is checked."""
import re, struct

class BadMap(Exception): pass

LINE = dict(v1=0, v2=0, sidefront=-1, sideback=-1, special=0, id=-1, arg0=0, arg1=0, arg2=0, arg3=0, arg4=0)
SIDE = dict(sector=0, offsetx=0, offsety=0, texturetop="-", texturebottom="-", texturemiddle="-")
SECTOR = dict(heightfloor=0, heightceiling=0, texturefloor="-", textureceiling="-", lightlevel=160, special=0, id=0)
THING = dict(x=0.0, y=0.0, height=0.0, angle=0, type=0, id=0, special=0, arg0=0)
TOKEN = re.compile(r'\s*(?:"((?:[^"\\]|\\.)*)"|([^\s"{}=;]+)|([{}=;]))')

def tokens(text):
    text = re.sub(r"/\*.*?\*/", " ", re.sub(r"//[^\n]*", "", text), flags=re.S)
    at = 0; end = len(text.rstrip())
    while at < end:
        m = TOKEN.match(text, at)
        if not m: raise BadMap(f"unreadable text at {at}")
        at = m.end(); yield m.group(1), m.group(2), m.group(3)

def value(quoted, word):
    if quoted is not None: return quoted
    if word in ("true", "false"): return word == "true"
    try: return int(word, 0)
    except ValueError: return float(word)

def parse(text):
    kinds = dict(vertex=[], linedef=[], sidedef=[], sector=[], thing=[])
    base = dict(vertex={}, linedef=LINE, sidedef=SIDE, sector=SECTOR, thing=THING)
    t = tokens(text); head = {}
    for q, w, p in t:
        if w is None: raise BadMap("expected a name")
        name = w.lower(); _, _, p = next(t)
        if p == "=":
            q, w, _ = next(t); head[name] = value(q, w)
            if next(t)[2] != ";": raise BadMap("expected ;")
            continue
        if p != "{" or name not in kinds: raise BadMap(f"unknown block {name}")
        d = dict(base[name])
        while True:
            q, w, p = next(t)
            if p == "}": break
            if w is None or next(t)[2] != "=": raise BadMap("expected name = value")
            q, v, _ = next(t); d[w.lower()] = value(q, v)
            if next(t)[2] != ";": raise BadMap("expected ;")
        kinds[name].append(d)
    return head, kinds

def nodes(b, verts, nlines):
    """extended GL nodes -> (vertices, [subsector: [(v1, v2, line or None, side)]], nodes)"""
    kind = b[:4]
    if kind not in (b"XGLN", b"XGL2", b"XGL3"): raise BadMap(f"nodes of kind {kind!r}")
    at = 4
    def take(fmt):
        nonlocal at
        n = struct.calcsize(fmt)
        if at + n > len(b): raise BadMap("nodes cut short")
        r = struct.unpack_from(fmt, b, at); at += n; return r
    def count(size):
        n, = take("<I")
        if n * size > len(b): raise BadMap("nodes: impossible count")
        return n
    org, = take("<I"); new = count(8)
    if org != len(verts): raise BadMap("nodes are for another map")
    pts = list(verts) + [(x / 65536, y / 65536) for x, y in (take("<ii") for _ in range(new))]
    sizes = [take("<I")[0] for _ in range(count(4))]
    fmt = "<IIHB" if kind == b"XGLN" else "<IIIB"; none = 0xffff if kind == b"XGLN" else 0xffffffff
    raw = [take(fmt) for _ in range(count(struct.calcsize(fmt)))]
    if sum(sizes) != len(raw): raise BadMap("nodes: pieces do not add up")
    subs, k = [], 0
    for n in sizes:
        if n < 3: raise BadMap("nodes: a floor piece with under three edges")
        s = raw[k:k + n]; k += n
        if any(v[0] >= len(pts) or v[3] > 1 or (v[2] != none and v[2] >= nlines) for v in s): raise BadMap("nodes: bad index")
        subs.append([(v[0], s[(i + 1) % n][0], None if v[2] == none else v[2], v[3]) for i, v in enumerate(s)])
    fmt, unit = ("<4i8h2I", 65536) if kind == b"XGL3" else ("<4h8h2I", 1)
    out = []
    for i in range(count(struct.calcsize(fmt))):
        r = take(fmt)
        for c in r[12:]:
            if (c & 0x7fffffff) >= (len(subs) if c & 0x80000000 else i): raise BadMap("nodes: bad child")
        out.append((*(v / unit for v in r[:4]), *r[4:]))
    return pts, subs, out

def binary(m):
    """Hexen's layout -> the same dictionaries UDMF gives (nodes are Doom's own)"""
    rec = lambda n, f: [struct.unpack_from(f, m[n], i) for i in range(0, len(m[n]) - struct.calcsize(f) + 1, struct.calcsize(f))]
    s8 = lambda b: b.split(b"\0")[0].decode("latin1")
    k = dict(vertex=[dict(x=x, y=y) for x, y in rec("VERTEXES", "<hh")], linedef=[], sidedef=[], sector=[], thing=[])
    for v1, v2, fl, sp, a0, a1, a2, a3, a4, f, b in rec("LINEDEFS", "<3H6B2H"):
        act = (fl >> 10) & 7
        d = dict(LINE, v1=v1, v2=v2, sidefront=-1 if f == 0xffff else f, sideback=-1 if b == 0xffff else b, special=sp, arg0=a0, arg1=a1, arg2=a2, arg3=a3, arg4=a4)
        for bit, n in enumerate(("blocking", "blockmonsters", "twosided", "dontpegtop", "dontpegbottom", "secret", "blocksound", "dontdraw", "mapped", "repeatspecial")): d[n] = bool(fl >> bit & 1)
        for n in {0: ("playercross",), 1: ("playeruse",), 2: ("monstercross",), 3: ("impact",), 4: ("playerpush",), 5: ("missilecross",)}.get(act, ()): d[n] = True
        if sp == 121: d["id"] = a0; d["special"] = 0
        k["linedef"].append(d)
    for x, y, t, bo, mi, sec in rec("SIDEDEFS", "<hh8s8s8sH"): k["sidedef"].append(dict(SIDE, offsetx=x, offsety=y, texturetop=s8(t), texturebottom=s8(bo), texturemiddle=s8(mi), sector=sec))
    for f, c, ft, ct, l, sp, tag in rec("SECTORS", "<hh8s8shHH"): k["sector"].append(dict(SECTOR, heightfloor=f, heightceiling=c, texturefloor=s8(ft), textureceiling=s8(ct), lightlevel=l, special=sp, id=tag))
    for tid, x, y, z, an, ty, fl, sp, a0, a1, a2, a3, a4 in rec("THINGS", "<HhhhHHH6B"):
        k["thing"].append(dict(THING, id=tid, x=x, y=y, height=z, angle=an, type=ty, special=sp, arg0=a0, arg1=a1, arg2=a2, arg3=a3, arg4=a4,
            skill1=bool(fl & 1), skill2=bool(fl & 1), skill3=bool(fl & 2), skill4=bool(fl & 4), skill5=bool(fl & 4), ambush=bool(fl & 8), single=bool(fl & 256), coop=bool(fl & 512), dm=bool(fl & 1024)))
    return k

def classic(m, npts, nlines, nsides):
    """Doom's own SEGS, SSECTORS and NODES -> the same shape nodes() gives, without the open edges"""
    rec = lambda n, f: [struct.unpack_from(f, m[n], i) for i in range(0, len(m[n]) - struct.calcsize(f) + 1, struct.calcsize(f))]
    segs, subs, raw = rec("SEGS", "<HHhHhh"), rec("SSECTORS", "<HH"), rec("NODES", "<4h8h2H")
    if any(s[0] >= npts or s[1] >= npts or s[3] >= nlines or s[4] not in (0, 1) for s in segs): raise BadMap("segs: bad index")
    if any(n < 1 or f + n > len(segs) for n, f in subs): raise BadMap("subsectors: bad index")
    out = []
    for i, n in enumerate(raw):
        kids = [(c & 0x7fff) | 0x80000000 if c & 0x8000 else c for c in n[12:]]
        if any((c & 0x7fffffff) >= (len(subs) if c & 0x80000000 else i) for c in kids): raise BadMap("nodes: bad child")
        out.append((*n[:12], *kids))
    return [[(s[0], s[1], s[3], s[4]) for s in segs[f:f + n]] for n, f in subs], out

def read(lumps):
    """lumps: {name: bytes} -> dict(vertex, linedef, sidedef, sector, thing, points, subs, nodes, script)"""
    if "TEXTMAP" in lumps: head, k = parse(lumps["TEXTMAP"].decode("latin1"))
    else: k = binary(lumps)
    nv, ns, nc = len(k["vertex"]), len(k["sidedef"]), len(k["sector"])
    for l in k["linedef"]:
        if not (0 <= l["v1"] < nv and 0 <= l["v2"] < nv and 0 <= l["sidefront"] < ns and -1 <= l["sideback"] < ns): raise BadMap("a line with a bad index")
    for s in k["sidedef"]:
        if not 0 <= s["sector"] < nc: raise BadMap("a side with a bad index")
    pts = [(v["x"], v["y"]) for v in k["vertex"]]
    k["points"], k["subs"], k["nodes"] = nodes(lumps["ZNODES"], pts, len(k["linedef"])) if "ZNODES" in lumps else (pts, *classic(lumps, nv, len(k["linedef"]), ns))
    k["closed"] = "ZNODES" in lumps  # floor pieces have all their edges
    k["behavior"] = lumps.get("BEHAVIOR", b"")
    k["script"] = re.sub(r"//[^\n]*", "", re.sub(r"/\*.*?\*/", "", lumps.get("SCRIPTS", b"").decode("latin1"), flags=re.S))
    return k
