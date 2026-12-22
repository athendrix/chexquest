"""Turn a Doom-format map into what the client draws: convex floor polygons and wall pieces.

Doom's BSP leaves have only their walls; the open sides are found here by cutting the map's
bounding box with the partition lines, so the console never has to."""
import math, struct

SUB = 0x8000
s16 = lambda v: max(-32768, min(32767, round(v)))

def recs(b, fmt):
    n = struct.calcsize(fmt); return [struct.unpack_from(fmt, b, i * n) for i in range(len(b) // n)]

def clip(poly, x, y, dx, dy):
    """keep the part right of the line (Doom's front side)"""
    out = []
    side = [(p[0] - x) * dy - (p[1] - y) * dx for p in poly]
    eps = 1e-3 * (abs(dx) + abs(dy))
    for i, p in enumerate(poly):
        q, a, b = poly[(i + 1) % len(poly)], side[i], side[(i + 1) % len(poly)]
        if a >= -eps: out.append(p)
        if (a > eps and b < -eps) or (a < -eps and b > eps):
            t = a / (a - b); out.append((p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t))
    return out

def clean(poly):
    out = []
    for p in poly:
        if not out or abs(p[0] - out[-1][0]) + abs(p[1] - out[-1][1]) > 0.02: out.append(p)
    while len(out) > 1 and abs(out[0][0] - out[-1][0]) + abs(out[0][1] - out[-1][1]) <= 0.02: out.pop()
    return out if len(out) > 2 else []

def write(path, secs, sides, lines, segs, subs, nodes, pv, nverts, stacks=(), secx=(), sidex=(), leaves=()):
    """secs: (floor, ceiling, pics, light, special, 6 plane numbers) and so on, as cl.h has them"""
    out = bytearray(struct.pack("<4s12i", b"CQG3", len(secs), len(sides), len(lines), len(segs), len(subs), len(nodes), len(pv), nverts, len(stacks), len(secx), len(sidex), len(leaves)))
    for s in secs: out += struct.pack("<iiHHhh6f", *s)
    for s in sides: out += struct.pack("<hhHHHH", s16(s[0]), s16(s[1]), *s[2:])
    for l in lines: out += struct.pack("<hhhhHH", *map(s16, l[:4]), l[4], l[5])
    for s in segs: out += struct.pack("<5fHHHH", *s)
    for s in subs: out += struct.pack("<5i", *s)
    for n in boxed(nodes, segs, subs, pv): out += struct.pack("<4f8h2I", *n)
    for p in pv: out += struct.pack("<2f", *p)
    for s in stacks: out += struct.pack("<2i4H", *s)
    for s in secx: out += struct.pack("<10f2h", *s)
    for s in sidex: out += struct.pack("<8h2f", *s)
    for s in leaves: out += struct.pack("<4f2H2f", *s)
    open(path, "wb").write(out)

def boxed(nodes, segs, subs, pv):
    """The nodes, each side's box measured again. The maps' own boxes only hold the walls, which was enough when floors
    were drawn as part of them. Ours are pieces that reach further, and were skipped while still in sight."""
    def box(k):
        if not k & 0x80000000: b = done[k]; return max(b[0], b[4]), min(b[1], b[5]), min(b[2], b[6]), max(b[3], b[7])
        _, first, cnt, p, n = subs[k & 0x7fffffff]
        at = pv[p:p + n] + [q for s in segs[first:first + cnt] for q in ((s[0], s[1]), (s[2], s[3]))]
        if not at: return -32768, 32767, 32767, -32768  # nothing: any other box wins
        x, y = [q[0] for q in at], [q[1] for q in at]
        return s16(math.ceil(max(y))), s16(math.floor(min(y))), s16(math.floor(min(x))), s16(math.ceil(max(x)))
    done = []
    for n in nodes: done.append((*box(n[12]), *box(n[13])))  # children come first
    return [(*n[:4], *b, *n[12:]) for n, b in zip(nodes, done)]

def pieces(verts, segs, subs, nodes, cut):
    """the convex floor polygon of each subsector; segs: (v1, v2, ..), subs: (count, first); cut(seg) = the two ends of
    its line if it is a solid wall, else (None, None): between two rooms the partitions alone decide"""
    xs, ys = [v[0] for v in verts], [v[1] for v in verts]
    box = [(min(xs) - 64, min(ys) - 64), (min(xs) - 64, max(ys) + 64), (max(xs) + 64, max(ys) + 64), (max(xs) + 64, min(ys) - 64)]
    polys = [[] for _ in subs]; stack = [(len(nodes) - 1 if nodes else 0x80000000, box)]
    while stack:
        n, poly = stack.pop()
        if n & 0x80000000:
            n &= 0x7fffffff; cnt, first = subs[n]
            for s in segs[first:first + cnt]:
                a, b = cut(s)  # the whole line: a short piece's rounded ends point slightly wrong and shave off floor
                if poly and a and a != b: poly = clip(poly, a[0], a[1], b[0] - a[0], b[1] - a[1])
            polys[n] = clean(poly); continue
        x, y, dx, dy = nodes[n][:4]
        stack.append((nodes[n][12], clip(poly, x, y, dx, dy) if poly else poly))
        stack.append((nodes[n][13], clip(poly, x, y, -dx, -dy) if poly else poly))
    return polys

def room(poly, walls, sector):
    """The room a floor piece belongs to: that of its walls, unless they all face away from it, as a few maps have it.
    Then it is the room behind them. walls: ((x1, y1), (x2, y2), room behind or None)"""
    if not poly or not walls: return sector
    for (x1, y1), (x2, y2), back in walls:
        n = math.hypot(x2 - x1, y2 - y1)
        if back is None or not n: return sector
        ahead = [((x - x1) * (y2 - y1) - (y - y1) * (x2 - x1)) / n for x, y in poly]
        if max(ahead) > .5 or min(ahead) > -2: return sector  # in front, or only a sliver
    return walls[0][2]

def build_map(m, tex, flats, path):
    """the same for a cq3.Map"""
    num, fl = {}, {}
    for i, n in enumerate(tex): num.setdefault(n, i)
    for i, n in enumerate(flats): fl[n] = len(tex) + i
    t = lambda n: num.get(n.upper(), 0) if n != "-" else 0
    fx = lambda v: round(v * 65536); subs, nodes, P = m.k["subs"], m.k["nodes"], m.P
    real = [[e for e in s if e[2] is not None] for s in subs]; osub, oseg, pv, flat = [], [], [], []
    for s in real: flat.append((len(s), sum(c for c, _ in flat[-1:]) + (flat[-1][1] if flat else 0)))
    def cut(e):
        l = m.L[e[2]]; return (None, None) if l["sideback"] >= 0 else (P[l["v1"]], P[l["v2"]])
    polys = [clean([P[e[0]] for e in s]) for s in subs] if m.k["closed"] else pieces(P, [e for s in real for e in s], flat, nodes, cut)
    for s, (cnt, first), poly in zip(real, flat, polys):
        walls = [(P[a], P[b], m.S[bk]["sector"] if bk >= 0 else None) for a, b, l, d in s for bk in [m.L[l]["sidefront" if d else "sideback"]]]
        osub.append((room(poly, walls, m.sector_of(s)), first, cnt, len(pv), len(poly))); pv += poly
        for a, b, l, d in s:
            ln = m.L[l]; sd, bk = (ln["sidefront"], ln["sideback"])[::1 - 2 * d]; o = P[ln["v2" if d else "v1"]]
            off = ((P[a][0] - o[0]) ** 2 + (P[a][1] - o[1]) ** 2) ** .5
            oseg.append((*P[a], *P[b], off, sd, bk if bk >= 0 else 0xffff, l, d))
    flag = lambda l: (1 if l.get("blocking") else 0) | (4 if l["sideback"] >= 0 else 0) | (8 if l.get("dontpegtop") else 0) | (16 if l.get("dontpegbottom") else 0) | (32 if l.get("secret") else 0) | (128 if l.get("dontdraw") else 0)
    secs = [(fx(s["heightfloor"]), fx(s["heightceiling"]), fl.get(s["texturefloor"].upper(), len(tex)), fl.get(s["textureceiling"].upper(), len(tex)), s["lightlevel"], 0,
             f[0], f[1], c[0], c[1], f[2] - s["heightfloor"], c[2] - s["heightceiling"]) for s, (f, c) in zip(m.C, m.planes)]
    write(path, secs, [(s["offsetx"], s["offsety"], t(s["texturetop"]), t(s["texturebottom"]), t(s["texturemiddle"]), s["sector"]) for s in m.S],
          [(*P[l["v1"]], *P[l["v2"]], flag(l), 0) for l in m.L], oseg, osub, nodes, pv, len(P),
          [(tg, c, min(255, max(0, al)), fg & 0xffff, t(m.S[sd]["texturemiddle"]), ty & 255) for tg, c, ty, fg, al, sd in m.stack],
          # pan, turn and scroll of each floor and ceiling; what sets each part of a wall apart
          [(*(float(s.get(k + p, 0) or 0) for p in ("floor", "ceiling") for k in ("xpanning", "ypanning")), *(math.radians(float(s.get("rotation" + p, 0) or 0)) for p in ("floor", "ceiling")),
            *m.scroll.get(i, (0, 0, 0, 0)), int(s.get("lightfloor", 0) or 0), int(s.get("lightceiling", 0) or 0)) for i, s in enumerate(m.C)],
          [(*(s16(s.get(k + p, 0) or 0) for k in ("offsetx_", "offsety_") for p in ("top", "mid", "bottom")), s16(s.get("light", 0) or 0), 1 if s.get("lightabsolute") else 0, *m.wallscroll.get(i, (0, 0))) for i, s in enumerate(m.S)],
          [(x1, y1, x2, y2, t(p), n, float(d[0]), float(d[1])) for x1, y1, x2, y2, p, n, d in m.leafwalls])
    return len(osub), sum(1 for p in polys if not p)

def build(m, tex, flats, path):
    """m: {lump name: bytes}; tex/flats: name lists giving the server's numbers"""
    num = {}
    for i, n in enumerate(tex): num.setdefault(n, i)
    fl = {n: len(tex) + i for i, n in enumerate(flats)}  # picture numbers: flats follow the textures
    name = lambda b: b.split(b"\0")[0].decode("latin1").upper()
    verts = recs(m["VERTEXES"], "<hh"); lines = recs(m["LINEDEFS"], "<7H"); sides = recs(m["SIDEDEFS"], "<hh8s8s8sh")
    secs = recs(m["SECTORS"], "<hh8s8shhh"); segs = recs(m["SEGS"], "<HHhHhh"); subs = recs(m["SSECTORS"], "<HH")
    nodes = recs(m["NODES"], "<4h8h2H")
    kid = lambda k: (k & 0x7fff) | 0x80000000 if k & SUB else k
    nodes = [(*n[:12], kid(n[12]), kid(n[13])) for n in nodes]
    def cut(s):
        l = lines[s[3]]; return (None, None) if l[2] & 4 else (verts[l[s[4]]], verts[l[1 - s[4]]])
    polys = pieces(verts, segs, subs, nodes, cut)
    pv, osub, oseg = [], [], []
    t = lambda b: num.get(name(b), 0) if name(b) != "-" else 0
    for i, (cnt, first) in enumerate(subs):
        l = lines[segs[first][3]]; sd = l[5 + segs[first][4]]
        walls = [(verts[g[0]], verts[g[1]], sides[lines[g[3]][6 - g[4]]][5] if lines[g[3]][2] & 4 else None) for g in segs[first:first + cnt]]
        osub.append((room(polys[i], walls, sides[sd][5]), first, cnt, len(pv), len(polys[i]))); pv += polys[i]
    for s in segs:
        a, b, l = verts[s[0]], verts[s[1]], lines[s[3]]
        back = l[6 - s[4]] if (l[2] & 4) else 0xffff
        oseg.append((*a, *b, s[5], l[5 + s[4]], back, s[3], s[4]))
    write(path, [(s[0] << 16, s[1] << 16, fl.get(name(s[2]), 0), fl.get(name(s[3]), 0), s[4], s[5], 0, 0, 0, 0, 0, 0) for s in secs],
          [(s[0], s[1], t(s[2]), t(s[3]), t(s[4]), s[5]) for s in sides], [(*verts[l[0]], *verts[l[1]], l[2], l[3]) for l in lines], oseg, osub, nodes, pv, len(verts))
    return len(osub), sum(1 for p in polys if not p)
