"""Are there holes in the floors? Picks points along every wall and all over each level, and checks that the floor piece
the game would find there really covers them. usage: holes.py FILE.geo..."""
import math, random, struct, sys

def check(path, tries=40000):
    b = open(path, "rb").read(); n = struct.unpack_from("<12i", b, 4); o = 52
    def take(count, fmt):
        nonlocal o
        s = struct.calcsize(fmt); r = [struct.unpack_from(fmt, b, o + s * i) for i in range(count)]; o += s * count
        return r
    secs, sides, lines, segs = take(n[0], "<iiHHhh6f"), take(n[1], "<hhHHHH"), take(n[2], "<hhhhHH"), take(n[3], "<5fHHHH")
    subs, nodes, pts = take(n[4], "<5i"), take(n[5], "<4f8h2I"), take(n[6], "<2f")
    rnd = random.Random(5); hit = miss = 0; worst = {}
    for i in range(tries):
        s = segs[rnd.randrange(len(segs))]; dx, dy = s[2] - s[0], s[3] - s[1]; l = math.hypot(dx, dy)
        if l < 1: continue
        t, d = rnd.random(), rnd.choice((.3, 1, 3, 8, 20))  # in front of a wall, close by or further off
        x, y = s[0] + dx * t + dy / l * d, s[1] + dy * t - dx / l * d
        k = len(nodes) - 1 if nodes else 0x80000000
        while not k & 0x80000000:
            m = nodes[k]; k = m[13] if (x - m[0]) * m[3] - (y - m[1]) * m[2] <= 0 else m[12]
        q = subs[k & 0x7fffffff]
        if any((x - g[0]) * (g[3] - g[1]) - (y - g[1]) * (g[2] - g[0]) < -.05 * math.hypot(g[2] - g[0], g[3] - g[1]) for g in segs[q[1]:q[1] + q[2]] if g[6] == 0xffff): continue  # behind a wall: outside
        p = pts[q[3]:q[3] + q[4]]; hit += 1; out = 0
        if len(p) < 3: out = 99
        else:
            for sign in (1, -1):
                e = max(sign * ((x - a[0]) * (c[1] - a[1]) - (y - a[1]) * (c[0] - a[0])) / (math.hypot(c[0] - a[0], c[1] - a[1]) or 1) for a, c in zip(p, p[1:] + p[:1]))
                out = e if sign == 1 else min(out, e)
        if out > .1: miss += 1; worst[k & 0x7fffffff] = max(out, worst.get(k & 0x7fffffff, 0))
    return hit, miss, sorted(((round(v, 1), k) for k, v in worst.items()), reverse=True)[:4]

if __name__ == "__main__":
    bad = 0
    for path in sys.argv[1:]:
        hit, miss, worst = check(path); ok = miss < hit * .005; bad += not ok
        print(f"{path.rsplit('/', 1)[-1]}: {miss} of {hit} spots have no floor,", "ok" if ok else "BAD", worst if miss else "")
    sys.exit(bad > 0)
