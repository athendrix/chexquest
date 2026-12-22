"""Turn a Doom-format map into what the client draws: convex floor polygons and wall pieces.

Doom's BSP leaves have only their walls; the open sides are found here by cutting the map's
bounding box with the partition lines, so the console never has to."""
import struct

SUB = 0x8000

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

def build(m, tex, flats, path):
    """m: {lump name: bytes}; tex/flats: name lists giving the server's numbers"""
    num = {}
    for i, n in enumerate(tex): num.setdefault(n, i)
    fl = {n: len(tex) + i for i, n in enumerate(flats)}  # picture numbers: flats follow the textures
    name = lambda b: b.split(b"\0")[0].decode("latin1").upper()
    verts = recs(m["VERTEXES"], "<hh"); lines = recs(m["LINEDEFS"], "<7H"); sides = recs(m["SIDEDEFS"], "<hh8s8s8sh")
    secs = recs(m["SECTORS"], "<hh8s8shhh"); segs = recs(m["SEGS"], "<HHhHhh"); subs = recs(m["SSECTORS"], "<HH")
    nodes = recs(m["NODES"], "<4h8h2H")
    xs, ys = [v[0] for v in verts], [v[1] for v in verts]
    box = [(min(xs) - 64, min(ys) - 64), (min(xs) - 64, max(ys) + 64), (max(xs) + 64, max(ys) + 64), (max(xs) + 64, min(ys) - 64)]
    polys = [[] for _ in subs]
    stack = [(len(nodes) - 1 if nodes else SUB, box)]
    while stack:
        n, poly = stack.pop()
        if n & SUB:
            cnt, first = subs[n & ~SUB]
            for s in segs[first:first + cnt]:
                a, b = verts[s[0]], verts[s[1]]
                if poly and (a != b): poly = clip(poly, a[0], a[1], b[0] - a[0], b[1] - a[1])
            polys[n & ~SUB] = clean(poly); continue
        x, y, dx, dy = nodes[n][:4]
        stack.append((nodes[n][12], clip(poly, x, y, dx, dy) if poly else poly))
        stack.append((nodes[n][13], clip(poly, x, y, -dx, -dy) if poly else poly))
    pv, osub, oseg = [], [], []
    t = lambda b: num.get(name(b), 0) if name(b) != "-" else 0
    for i, (cnt, first) in enumerate(subs):
        l = lines[segs[first][3]]; sd = l[5 + segs[first][4]]
        osub.append((sides[sd][5], first, cnt, len(pv), len(polys[i]))); pv += polys[i]
    for s in segs:
        a, b, l = verts[s[0]], verts[s[1]], lines[s[3]]
        back = l[6 - s[4]] if (l[2] & 4) else 0xffff
        oseg.append((*a, *b, s[5], l[5 + s[4]], back, s[3], s[4]))
    out = bytearray(struct.pack("<4s9i", b"CQG1", len(secs), len(sides), len(lines), len(oseg), len(osub), len(nodes), len(pv), len(verts), 0))
    for s in secs: out += struct.pack("<iiHHhh4f", s[0] << 16, s[1] << 16, fl.get(name(s[2]), 0), fl.get(name(s[3]), 0), s[4], s[5], 0, 0, 0, 0)
    for s in sides: out += struct.pack("<hhHHHH", s[0], s[1], t(s[2]), t(s[3]), t(s[4]), s[5])
    for l in lines: out += struct.pack("<hhhhHH", *verts[l[0]], *verts[l[1]], l[2], l[3])
    for s in oseg: out += struct.pack("<4ffHHHH", *s)
    for s in osub: out += struct.pack("<5i", *s)
    for n in nodes:
        c = [(k & 0x7fff) | 0x80000000 if k & SUB else k for k in n[12:14]]
        out += struct.pack("<4h8h2I", *n[:12], *c)
    for p in pv: out += struct.pack("<2f", *p)
    open(path, "wb").write(out)
    return len(osub), sum(1 for p in polys if not p)
