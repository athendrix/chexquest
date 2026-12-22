"""Chex Quest 3's maps -> tables the server can use directly. Slopes become planes, 3D floors a list
per sector, and map scripts a short list of checked actions, so the console interprets nothing."""
import collections, re, struct
import udmf

# what a line does when triggered (server/sv_ext.c has the same list)
ACT = {n: i for i, n in enumerate("NONE DOOR_OPEN DOOR_CLOSE DOOR_RAISE FLOOR_LOWER_VALUE CEILING_LOWER_VALUE FLOOR_LOWER_NEAREST ELEVATOR_NEAREST PLAT_DOWN_WAIT_UP PLAT_UP_WAIT_DOWN "
    "TELEPORT EXIT LIGHT SET_TEXTURE TEXTURE_WHILE_MOVING SOUND POLY_SWING POLY_SLIDE DELAY IF_NONE_LEFT MUSIC MESSAGE TOGGLE_TEXTURE FLOOR_RAISE_NEAREST WAIT_MOVING FLOOR_LOWER_LOWEST PLAT_PERPETUAL".split())}
CROSS, USE, SHOOT, MONSTER, REPEAT, USEBACK = 1, 2, 4, 8, 16, 32
SCRIPT = re.compile(r'script\s+"(\w+)"\s*(?:\(([^)]*)\))?\s*((?:OPEN|CLIENTSIDE|\s)*)\{', re.I)
CALL = re.compile(r'(\w+)\s*\(((?:"[^"]*"|[^()"])*)\)\s*;')

def scripts(text):
    """-> {lower name: (is OPEN, [(function, [args])])}"""
    out = {}
    for m in SCRIPT.finditer(text):
        depth, e = 1, m.end()
        while depth and e < len(text): depth += {"{": 1, "}": -1}.get(text[e], 0); e += 1
        calls = [(f.lower(), [int(a) if re.fullmatch(r"-?\d+", a) else a.strip('"') for a in (s.strip() for s in arg.split(","))]) for f, arg in CALL.findall(text[m.end():e])]
        out[m[1].lower()] = ("open" in m[3].lower(), calls)
    return out

def compiled(b):
    """Compiled scripts, for a map without their text: {number: calls}. Knows only "delay" and
    calls of a line special with plain numbers; a script with anything else is left out."""
    out = {}
    if len(b) < 24 or b[:4] != b"ACS\0": return out
    at = b.find(b"SPTR")
    if at < 0 or at + 8 > len(b): return out
    for i in range(struct.unpack_from("<i", b, at + 4)[0] // 8):
        if at + 16 + 8 * i > len(b): break
        num, _, _, p = struct.unpack_from("<hBBi", b, at + 8 + 8 * i); stack, calls = [], []
        while 0 <= p < len(b) - 2 and len(calls) < 32:
            op = b[p]
            if op == 1: out[num] = calls; break                                             # terminate
            elif op == 167: stack.append(b[p + 1]); p += 2                                  # push a byte
            elif op == 55 and stack: calls.append(("delay", [stack.pop()])); p += 1
            elif op == 4 and stack and b[p + 1] == 243: calls.append(("exit_normal", [stack.pop()])); p += 2
            else: break
    return out

sound_names = {}  # logical name -> sound; set by build_data.py
def wall_faces(text):
    """the scripts that only put one picture on one line's walls: {name: (line id, picture)}"""
    out = {}
    for n, (_, calls) in scripts(re.sub(r"//[^\n]*", "", text)).items():
        if calls and all(f == "setlinetexture" and len(a) == 4 and isinstance(a[0], int) for f, a in calls) and len({(a[0], a[3]) for _, a in calls}) == 1: out[n] = (calls[0][1][0], calls[0][1][3].upper())
    return out

class Map:
    def __init__(self, lumps, note):
        self.k = k = udmf.read(lumps); self.note = note
        self.L, self.S, self.C, self.T, self.P = k["linedef"], k["sidedef"], k["sector"], k["thing"], k["points"]
        self.tag = collections.defaultdict(list)
        for i, s in enumerate(self.C):
            for t in {s["id"], *map(int, str(s.get("moreids", "")).split())}: self.tag[t].append(i)
        self.sc = scripts(k["script"]); self.sc.update({str(n): (False, c) for n, c in compiled(k["behavior"]).items()}); self.names = {}; self.sounds = {}
        self.planes = [[[0.0, 0.0, float(s["heightfloor"])], [0.0, 0.0, float(s["heightceiling"])]] for s in self.C]
        self.slopes(); self.stacks(); self.moving(); self.sliding()
    def side(self, l, back): i = l["sideback" if back else "sidefront"]; return None if i < 0 else self.S[i]["sector"]
    def slopes(self):
        corners = collections.defaultdict(set)
        for l in self.L:
            for b in (0, 1):
                s = self.side(l, b)
                if s is not None: corners[s] |= {l["v1"], l["v2"]}
        for l in self.L:
            if l["special"] != 181: continue
            f, b = self.side(l, 0), self.side(l, 1)
            if b is None: self.note("one-sided slope line"); continue
            for part, key in ((0, "heightfloor"), (1, "heightceiling")):
                which = l[f"arg{part}"] & 3
                if which not in (1, 2): continue
                me, other = (f, b) if which == 1 else (b, f)
                (x1, y1), (x2, y2) = self.P[l["v1"]], self.P[l["v2"]]; dx, dy = x2 - x1, y2 - y1; n = (dx * dx + dy * dy) ** .5
                dist = lambda v: ((self.P[v][0] - x1) * dy - (self.P[v][1] - y1) * dx) / n
                far = dist(max(sorted(corners[me]), key=lambda v: abs(dist(v))))
                if abs(far) < 1: continue
                near, end = self.C[other][key], self.C[me][key]; g = (end - near) / far
                a, c = g * dy / n, -g * dx / n
                self.planes[me][part] = [a, c, near - a * x1 - c * y1]
        for l in self.L:
            if l["special"] != 118: continue
            f, b = self.side(l, 0), self.side(l, 1)
            for i, (s, part) in enumerate(((f, 0), (f, 1), (b, 0), (b, 1))):
                if l[f"arg{i}"] and s is not None and self.tag[l[f"arg{i}"]]: self.planes[s][part] = list(self.planes[self.tag[l[f"arg{i}"]][0]][part])
            if b is not None:
                for bit, to, fr, part in ((1, b, f, 0), (2, f, b, 0), (4, b, f, 1), (8, f, b, 1)):
                    if l["arg4"] & bit: self.planes[to][part] = list(self.planes[fr][part])
    def stacks(self):
        self.stack = []
        for l in self.L:
            if l["special"] == 160:
                for t in self.tag[l["arg0"]]: self.stack.append((t, self.side(l, 0), l["arg1"], l["arg2"], l["arg3"], l["sidefront"]))
        self.stack.sort(key=lambda s: (s[0], -self.C[s[1]]["heightceiling"]))
    def moving(self):
        """scripts that run from the start: what scrolls (client) and what carries things along (server)"""
        self.scroll = collections.defaultdict(lambda: [0.0] * 4); self.wallscroll = {}; self.carry = []
        for name, (always, calls) in self.sc.items():
            for f, a in calls if always else ():
                if f in ("scroll_floor", "scroll_ceiling") and len(a) == 4:
                    p = 2 * (f == "scroll_ceiling")
                    for i in self.tag[a[0]]:
                        if p or a[3] in (0, 2): self.scroll[i][p] -= a[1] / 32; self.scroll[i][p + 1] += a[2] / 32
                        if not p and a[3] > 0: self.carry.append((i, round(a[1] * 65536 / 32 * 3 / 32), round(a[2] * 65536 / 32 * 3 / 32)))
                elif f == "scroll_texture_both" and len(a) == 5:
                    for l in self.L:
                        if l["id"] == a[0]:
                            for k in ("sidefront", "sideback"):
                                if l[k] >= 0: self.wallscroll[l[k]] = ((a[1] - a[2]) / 64, (a[3] - a[4]) / 64)
                elif f == "sector_setcolor": pass  # a red tint; only for looks
                else: self.note(f"script {name} from the start: {f}{tuple(a)}")
    def sliding(self):
        """polyobject doors: box walls kept in a corner of the map, moved to where the door belongs"""
        at = {(t["type"], t["angle"]): (t["x"], t["y"]) for t in self.T if t["type"] in (9300, 9301)}
        first = {l["arg0"]: l for l in self.L if l["special"] == 1}; self.leaf = []; self.leafwalls = []
        for n in sorted(first):
            if (9300, n) not in at or (9301, n) not in at: self.note(f"sliding door {n} has no place"); continue
            dx, dy = (at[9301, n][k] - at[9300, n][k] for k in (0, 1)); walls = [first[n]]
            walls += [l for l in self.L if l["special"] == 8 and l["arg0"] == n and l["sideback"] < 0]
            ang, dist, mirror = {(l["arg2"], l["arg3"], first[n]["arg1"]) for l in walls[1:]}.pop(); step = {0: (1, 0), 64: (0, 1), 128: (-1, 0), 192: (0, -1)}.get(ang)
            if step is None or not 0 < dist < 256 or len(self.leaf) == 2: self.note(f"sliding door {n}: angle {ang}, distance {dist}"); continue
            p = [(self.P[l[v]][0] + dx, self.P[l[v]][1] + dy) for l in walls for v in ("v1", "v2")]
            xs, ys = [q[0] for q in p], [q[1] for q in p]
            for l, a, b in zip(walls, p[::2], p[1::2]): self.leafwalls.append((*a, *b, self.S[l["sidefront"]]["texturemiddle"], len(self.leaf), step))
            self.leaf.append((*(round(v * 65536) for v in (min(xs), min(ys), max(xs), max(ys))), *step, dist, max(1, walls[1]["arg1"] // 8), walls[1]["arg4"], n))
            self.names.setdefault(self.S[walls[0]["sidefront"]]["texturemiddle"].upper(), len(self.names))
    def tex(self, n): return self.names.setdefault(n.upper(), len(self.names))
    def sound(self, n): return self.sounds.setdefault(n.lower(), len(self.sounds))
    def action(self, sp, a, line):
        """one special with its arguments -> [(ACT, tag, a, b, c)]"""
        A = ACT; tag = a[0]
        if sp == 11: return [(A["DOOR_OPEN"], tag, a[1], 0, 0)]
        if sp in (12, 13): return [(A["DOOR_RAISE"], tag, a[1], a[2], a[3] if sp == 13 else 0)]
        if sp in (62, 206): return [(A["PLAT_DOWN_WAIT_UP"], tag, a[1], a[2], 8 if sp == 62 else a[3])]
        if sp == 64: return [(A["PLAT_UP_WAIT_DOWN"], tag, a[1], a[2], 0)]
        if sp == 21: return [(A["FLOOR_LOWER_LOWEST"], tag, a[1], 0, 0)]
        if sp == 70: return [(A["TELEPORT"], a[0], a[1], 0, 0)]
        if sp == 25: return [(A["FLOOR_RAISE_NEAREST"], tag, a[1], 0, 0)]
        if sp == 207: return [(A["PLAT_PERPETUAL"], tag, a[1], a[2], a[3])]
        if sp == 112: return [(A["LIGHT"], tag, a[1], 0, 0)]
        if sp == 243: return [(A["EXIT"], 0, 0, 0, 0)]
        self.note(f"line special {sp} {tuple(a)}"); return []
    def script(self, name, given=(), depth=0):
        if name.lower() not in self.sc or depth > 4: self.note(f"no script {name}"); return []
        A = ACT; out = []; calls = self.sc[name.lower()][1]
        for i, (f, a) in enumerate(calls):
            if f in ("acs_namedexecutewithresult", "acs_namedexecute"):
                if str(a[0]).lower() == "doorclose" and len(a) == 5: out.append((A["TEXTURE_WHILE_MOVING"], a[1], self.tex(a[2]), self.tex(a[4]), a[3]))
                else: out += self.script(a[0], a[1:], depth + 1)
            elif f == "door_open": out.append((A["DOOR_OPEN"], a[0], a[1], 0, 0))
            elif f == "door_close": out.append((A["DOOR_CLOSE"], a[0], a[1], 0, 0))
            elif f == "door_raise": out.append((A["DOOR_RAISE"], a[0], a[1], a[2], 0))
            elif f == "floor_lowerbyvalue": out.append((A["FLOOR_LOWER_VALUE"], a[0], a[1], a[2], 0))
            elif f == "ceiling_lowerbyvalue": out.append((A["CEILING_LOWER_VALUE"], a[0], a[1], a[2], 0))
            elif f == "floor_lowertonearest": out.append((A["FLOOR_LOWER_NEAREST"], a[0], a[1], 0, 0))
            elif f == "elevator_raisetonearest": out.append((A["ELEVATOR_NEAREST"], a[0], a[1], 0, 0))
            elif f == "exit_normal": out.append((A["EXIT"], 0, 0, 0, 0))
            elif f == "delay": out.append((A["DELAY"], 0, a[0], 0, 0))
            elif f == "polyobj_doorslide": out.append((A["POLY_SLIDE"], a[0], 0, 0, 0))
            elif f == "setlinetexture" and all(isinstance(v, int) for v in a[:3]) and len(a) == 4: out.append((A["SET_TEXTURE"], a[0], self.tex(a[3]), a[1], a[2]))
            elif f == "tagwait": out.append((A["WAIT_MOVING"], a[0], 0, 0, 0))
            elif f == "playsound":
                import audio
                names = [n for n, _ in audio.sfx_names()]; w = sound_names.get(str(a[1]).lower())
                if w in names: out.append((A["SOUND"], a[0], names.index(w), 0, 0))
                else: self.note(f"sound {a[1]}")
            elif f == "setmusic": out.append((A["MUSIC"], 0, 0, 0, 0))
            elif f in ("setlinespecial", "print", "spawn", "tagwait_"): pass  # these lines work once anyway
            elif f == "thingcount": out.append((A["IF_NONE_LEFT"], a[1], 0, 0, 0))
            else: self.note(f"script {name}: {f}{tuple(a)}")
        return out
    def triggers(self):
        """-> ([action list], {line: (when, lock, first action, count)})"""
        acts, when, seen = [], {}, {}
        for i, l in enumerate(self.L):
            sp = l["special"]; a = [l[f"arg{j}"] for j in range(5)]
            if sp in (0, 1, 8, 9, 57, 118, 160, 181, 208): continue  # 8 is the sliding doors themselves
            w = sum(b for n, b in (("playercross", CROSS), ("playeruse", USE), ("impact", SHOOT), ("monstercross", CROSS | MONSTER), ("monsteruse", USE | MONSTER), ("monsteractivate", MONSTER), ("repeatspecial", REPEAT), ("playeruseback", USEBACK)) if l.get(n))
            if not w & (CROSS | USE | SHOOT): self.note(f"special {sp} that nothing triggers"); continue
            lock = 0
            if sp in (80, 85): lst = self.script(l.get("arg0str", ""), a[2:]); lock = a[4] if sp == 85 else 0
            else: lst = self.action(sp, a, i); lock = a[3] if sp == 13 else 0
            if not lst: continue
            key = tuple(lst)
            if key not in seen: seen[key] = (len(acts), len(lst)); acts += lst
            when[i] = (w, lock, *seen[key])
        self.deaths, self.death_of = [], {}  # scripts that run when a creature is zorched
        for i, t in enumerate(self.T):
            if t.get("special") != 80: continue
            lst = self.script(str(t.get("arg0str") or t.get("arg0", 0)))
            if lst: self.deaths.append((len(acts), len(lst))); acts += lst; self.death_of[i] = len(self.deaths)
        return acts, when

    def lumps(self, name):
        """The server's version of the map. Same lump order as Doom's, wider records, and five more lumps."""
        fx = lambda v: max(-2 ** 31, min(2 ** 31 - 1, round(v * 65536))); t8 = lambda n: n.upper().encode("latin1")[:8].ljust(8, b"\0")
        acts, when = self.triggers(); subs, nodes = self.k["subs"], self.k["nodes"]
        pack = lambda f, rows: b"".join(struct.pack(f, *r) for r in rows)
        flag = lambda l: sum(b for n, b in (("blocking", 1), ("blockmonsters", 2), ("dontpegtop", 8), ("dontpegbottom", 16), ("secret", 32), ("blocksound", 64), ("dontdraw", 128), ("mapped", 256),
            ("blockplayers", 512), ("blockeverything", 1024), ("blockprojectiles", 2048), ("blockhitscan", 4096)) if l.get(n)) | (4 if l["sideback"] >= 0 else 0)
        lines = [(l["v1"], l["v2"], flag(l), l["id"] if l["id"] > 0 else 0, l["sidefront"], l["sideback"], *when.get(i, (0, 0, 0, 0))) for i, l in enumerate(self.L)]
        segs, ss = [], []
        for s in subs:
            real = [e for e in s if e[2] is not None]; ss.append((len(real), len(segs), self.sector_of(real)))
            for a, b, l, sd in real: segs.append((a, b, l, sd))
        skill = lambda t: (1 if t.get("skill1") or t.get("skill2") else 0) | (2 if t.get("skill3") else 0) | (4 if t.get("skill4") or t.get("skill5") else 0) | (8 if t.get("ambush") else 0) | (0 if t.get("single", True) else 16)
        return [(name, b"CQX1"),
            ("THINGS", pack("<iiihHHHH", [(fx(t["x"]), fx(t["y"]), fx(t["height"]), t["angle"], t["type"], skill(t), t["id"], self.death_of.get(i, 0)) for i, t in enumerate(self.T)])),
            ("LINEDEFS", pack("<iiIiiiHHHH", lines)),
            ("SIDEDEFS", pack("<ii8s8s8si", [(fx(s["offsetx"]), fx(s["offsety"]), t8(s["texturetop"]), t8(s["texturebottom"]), t8(s["texturemiddle"]), s["sector"]) for s in self.S])),
            ("VERTEXES", pack("<ii", [(fx(x), fx(y)) for x, y in self.P])),
            ("SEGS", pack("<iiii", segs)), ("SSECTORS", pack("<iii", ss)),
            ("NODES", pack("<4i8h2I", [(*map(fx, n[:4]), *n[4:]) for n in nodes])),
            ("SECTORS", pack("<ii8s8shhii6d", [(fx(s["heightfloor"]), fx(s["heightceiling"]), t8(s["texturefloor"]), t8(s["textureceiling"]), s["lightlevel"], self.special(s["special"]), s["id"], 0, *f, *c) for s, (f, c) in zip(self.C, self.planes)])),
            ("REJECT", b""), ("BLOCKMAP", self.blockmap()),
            ("STACKS", pack("<iiiiii", self.stack)), ("ACTIONS", pack("<Hhiii", acts)),
            ("NAMES", b"".join(t8(n) for n in self.names)), ("MORETAGS", pack("<ii", [(t, i) for t, v in sorted(self.tag.items()) if t for i in v])),
            ("DEATHS", pack("<HH", self.deaths)), ("CARRY", pack("<iii", self.carry)), ("LEAVES", pack("<10i", self.leaf))]
    def special(self, n):
        """-> Doom's own sector numbers: GZDoom keeps them from 64 up, with damage and secrets as extra bits"""
        if n & 0x400: return 9
        if n & 0x300: return {1: 7, 2: 5, 3: 16}[n >> 8 & 3]
        return n - 64 if 64 < n <= 81 else 8 if n == 1 else 0
    def sector_of(self, segs):
        if not segs: raise udmf.BadMap("a floor piece with no walls")
        l = self.L[segs[0][2]]; return self.side(l, segs[0][3])
    def blockmap(self):
        """32-bit version: origin, size, then for each 128-unit block an offset to a -1 ended line list"""
        xs, ys = [p[0] for p in self.P], [p[1] for p in self.P]; ox, oy = int(min(xs)) - 8, int(min(ys)) - 8
        w, h = int(max(xs) - ox) // 128 + 1, int(max(ys) - oy) // 128 + 1; cells = [[] for _ in range(w * h)]
        for i, l in enumerate(self.L):
            (x1, y1), (x2, y2) = self.P[l["v1"]], self.P[l["v2"]]; x1 -= ox; x2 -= ox; y1 -= oy; y2 -= oy
            for by in range(int(min(y1, y2)) // 128, int(max(y1, y2)) // 128 + 1):
                for bx in range(int(min(x1, x2)) // 128, int(max(x1, x2)) // 128 + 1):
                    s = [(x - x1) * (y2 - y1) - (y - y1) * (x2 - x1) for x in (bx * 128 - 1, bx * 128 + 129) for y in (by * 128 - 1, by * 128 + 129)]
                    if min(s) <= 0 <= max(s): cells[by * w + bx].append(i)
        out, at, seen = [], [], {}
        for c in cells:
            c = tuple(c)
            if c not in seen: seen[c] = 4 + w * h + len(out); out += [*c, -1]
            at.append(seen[c])
        return struct.pack(f"<{4 + len(at) + len(out)}i", ox, oy, w, h, *at, *out)
