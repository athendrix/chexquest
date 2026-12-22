"""Read the actor definitions in the player's own package and turn them into the engine's state and
thing tables. Base numbers come from the engine source (engine/doom/info.c) or the player's CHEX.EXE."""
import os, re, struct

HERE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../engine/doom/")
src = lambda n: re.sub(r"/\*.*?\*/", "", re.sub(r"//[^\n]*", "", open(HERE + n, encoding="latin1").read()), flags=re.S)
FIELDS = "doomednum spawnstate spawnhealth seestate seesound reactiontime attacksound painstate painchance painsound meleestate missilestate deathstate xdeathstate deathsound speed radius height mass damage activesound flags raisestate".split()
LABEL = dict(spawn="spawnstate", see="seestate", pain="painstate", melee="meleestate", missile="missilestate", death="deathstate", xdeath="xdeathstate", **{"raise": "raisestate"})
# same order as the list in engine/server/sv_rules.c
ACTIONS = "- A_Look A_Chase A_FaceTarget A_Pain A_Scream A_XScream A_NoBlocking A_Explode A_SkullAttack A_Hoof A_Metal A_SpidRefire A_CustomMeleeAttack A_CustomComboAttack A_CustomMissile ACS_NamedExecute".split()
FLAGS = {"solid": 2, "shootable": 4, "nogravity": 0x200, "spawnceiling": 0x100, "noblockmap": 0x10, "noblood": 0x80000}
# GZDoom's own classes that the definitions build on -> the engine's things
BASE = dict(LostSoul="SKULL", Cacodemon="HEAD", BaronOfHell="BRUISER", Cyberdemon="CYBORG", SpiderMastermind="SPIDER", DoomImpBall="TROOPSHOT", CacodemonBall="HEADSHOT", BaronBall="BRUISERSHOT")
BASENUM = dict(TechLamp=85, TechLamp2=86, HeartColumn=36, FloatingSkull=42, RedTorch=46, Meat4=60, NonsolidMeat2=59, NonsolidMeat3=61, NonsolidMeat5=62, BloodyTwitch=63, HeadOnAStick=27, HeadCandles=29, BurningBarrel=70,
    HangNoGuts=73, HangBNoBrain=74, HangTLookingDown=75, BrainStem=81, Infrared=2045, BlueSkull=40, YellowSkull=39, RedSkull=38, ExplosiveBarrel=2035, GreenTorch=45, Candlestick=34, DeadStick=25)
EXENUM = dict(FlemoidusCommonus=3004, FlemoidusBipedicus=9, ArmoredFlemoidusBipedicus=3001, FlemoidusCycloptisCommonus=3002)
REPLACES = dict(EXENUM, ChexSoul=3006, Flembrane=3003)

def enum(text, first, last):
    names = re.findall(r"\w+", text[text.index(first):text.index(last)]); return {n: i for i, n in enumerate(names)}
def tables():
    ih, sh, mh, ic = src("info.h"), src("sounds.h"), src("p_mobj.h"), src("info.c")
    k = {**enum(ih, "SPR_TROO", "NUMSPRITES"), **enum(ih, "S_NULL", "NUMSTATES"), **enum(ih, "MT_PLAYER", "NUMMOBJTYPES"), **enum(sh, "sfx_None", "NUMSFX"), "FRACUNIT": 65536}
    k.update({n: int(v, 0) for n, v in re.findall(r"(MF_\w+)\s*=\s*(\w+)", mh)})
    def num(e):
        total = 0
        for part in e.split("|"):
            p = 1
            for t in part.split("*"): t = t.strip(" \t\n()"); p *= int(t, 0) if re.fullmatch(r"-?(0x)?[0-9a-fA-F]+", t) else k[t]
            total |= p
        return total
    body = ic[ic.index("mobjinfo[NUMMOBJTYPES"):]; body = body[body.index("{") + 1:]
    rows = [[num(e) for e in r.split(",") if e.strip()] for r in re.findall(r"\{([^{}]*)\}", body)]
    rows = [dict(zip(FIELDS, r)) for r in rows if len(r) == 23]
    if len(rows) != 137: raise ValueError("engine thing table not understood")
    return k, rows

def actors(text):
    text = re.sub(r"//[^\n]*", "", re.sub(r"/\*.*?\*/", "", text, flags=re.S)); out = {}
    for m in re.finditer(r"^\s*actor\s+(\w+)(?:\s*:\s*(\w+))?(?:\s+replaces\s+(\w+))?(?:\s+(\d+))?\s*\{", text, re.I | re.M):
        depth, e = 1, m.end()
        while depth and e < len(text): depth += {"{": 1, "}": -1}.get(text[e], 0); e += 1
        body = text[m.end():e - 1]; st = re.search(r"\bstates\s*\{([^}]*)\}", body, re.I)
        props = {k.lower(): v for k, v in re.findall(r"^\s*(health|speed|radius|height|mass|painchance)\s+(-?\d+)", re.sub(r"\bstates\s*\{[^}]*\}", "", body, flags=re.I), re.I | re.M)}
        flags = [(s, f.lower()) for s, f in re.findall(r"([+-])(\w+)", re.sub(r"\bstates\s*\{[^}]*\}", "", body, flags=re.I)) if f.lower() in FLAGS]
        out[m[1]] = dict(parent=m[2], replaces=m[3], num=int(m[4]) if m[4] else None, props={k: int(v) for k, v in props.items()}, flags=flags, states=st[1] if st else "")
    return out

def compile(text, rules, note, faces={}):
    """rules: rules.bin's bytes -> (cq3.rul bytes, extra sprite names)"""
    names = sorted({t for _, t in faces.values()}); k, vanilla = tables(); defs = actors(text); nst, nmo = struct.unpack_from("<ii", rules, 4)
    exe = [dict(zip(FIELDS, struct.unpack_from("<23i", rules, 12 + 24 * nst + 92 * i))) for i in range(nmo)]
    import atlas
    sprites = atlas.sprite_names(); known = len(sprites); states, done, things = [], {}, []
    missiles = {n: k["MT_" + BASE[d["parent"]]] for n, d in defs.items() if d["parent"] in BASE and BASE[d["parent"]].endswith("SHOT")}
    def sprite(n):
        if n not in sprites: sprites.append(n)
        return sprites.index(n)
    def make(name):
        if name in done: return done[name]
        d = defs[name]; p = d["parent"]
        if p in defs and p != name: row, labels = (dict(x) for x in make(p))
        else:
            if p in EXENUM: row = dict(next(r for r in exe if r["doomednum"] == EXENUM[p]))
            elif p in BASE: row = dict(vanilla[k["MT_" + BASE[p]]])
            elif p in BASENUM: row = dict(next(r for r in vanilla if r["doomednum"] == BASENUM[p]))
            else:
                if p: note(f"actor {name}: base {p}")
                row = dict.fromkeys(FIELDS, 0); row.update(spawnhealth=1000, reactiontime=8, radius=20 << 16, height=16 << 16, mass=100)
            labels = {l: row[f] for l, f in LABEL.items() if row[f]}
        row = dict(row); labels = dict(labels)
        for a, f, scale in (("health", "spawnhealth", 1), ("speed", "speed", 1), ("radius", "radius", 65536), ("height", "height", 65536), ("mass", "mass", 1), ("painchance", "painchance", 1)):
            if a in d["props"]: row[f] = abs(d["props"][a]) * scale
        for s, f in d["flags"]: row["flags"] = row["flags"] | FLAGS[f] if s == "+" else row["flags"] & ~FLAGS[f]
        first, own, fix, start = nst + len(states), {}, [], None
        for ln in d["states"].splitlines():
            ln = ln.strip()
            if not ln: continue
            m = re.fullmatch(r"(\w+):", ln)
            if m: own[m[1].lower()] = nst + len(states); start = nst + len(states); continue
            w = ln.split(); low = w[0].lower()
            if low in ("loop", "stop", "goto", "wait"):
                if low == "goto": m = re.match(r"(\w+)(?:\s*\+\s*(\d+))?", ln[4:].strip()); fix.append((len(states) - 1, m[1].lower(), int(m[2] or 0)))
                else: states[-1][3] = {"loop": start, "stop": 0, "wait": nst + len(states) - 1}[low]
                continue
            # a random length becomes its middle value
            m = re.match(r"(\S+)\s+(\S+)\s+(?:random\s*\(\s*(\d+)\s*,\s*(\d+)\s*\)|(-?\d+))(.*)", ln, re.I)
            if not m: note(f"actor {name}: frame line {ln[:40]!r}"); continue
            tics = int(m[5]) if m[5] else (int(m[3]) + int(m[4])) // 2; rest = m[6]; bright = 0x8000 if re.search(r"\bbright\b", rest, re.I) else 0
            m = re.search(r"\b(A_\w+|ACS_NamedExecute)(?:\s*\((.*)\))?", rest); act, m1, m2 = 0, 0, 0
            if m:
                if m[1] in ACTIONS: act = ACTIONS.index(m[1])
                elif m[1] not in ("A_BossDeath", "A_SetFloorClip", "A_UnSetFloorClip", "A_SetTranslucent", "A_BarrelDestroy", "A_Respawn"): note(f"actor {name}: {m[1]}")
                if act == 16:
                    f = faces.get((m[2] or "").strip(' "').lower())
                    if f: m1, m2 = names.index(f[1]), f[0]
                    else: act = 0; note(f"actor {name}: script {m[2]}")
                elif act >= 13:
                    q = re.search(r'"(\w+)"', m[2] or ""); r = re.search(r"\((\d+)\s*,\s*(\d+)\)\s*\*\s*(\d+)", m[2] or "")
                    if act != 13: m1 = missiles.get(q[1] if q else "", k["MT_TROOPSHOT"])
                    if r: m2 = int(r[1]) | int(r[2]) << 8 | int(r[3]) << 16
            for c in w[1]:
                states.append([sprite(w[0].upper()), (ord(c) - 65) & 31 | bright, tics, nst + len(states) + 1, m1, m2, act])
        labels.update(own)
        for i, l, plus in fix: states[i][3] = labels.get(l, 0) + plus
        for l, f in LABEL.items(): row[f] = labels.get(l, 0)
        while row["spawnstate"] >= nst and states[row["spawnstate"] - nst][2] == 0: row["spawnstate"] = states[row["spawnstate"] - nst][3]
        done[name] = row, labels; return done[name]
    for n, d in defs.items():
        num = d["num"] or REPLACES.get(d["replaces"])
        if not num: continue
        row = dict(make(n)[0], doomednum=num); things.append(row)
    if any(not 0 <= s[3] < nst + len(states) for s in states): raise ValueError("a state leads nowhere")
    out = struct.pack("<4s4i", b"CQR2", len(states), len(things), len(sprites), len(names)) + b"".join(struct.pack("<7i", *s) for s in states) + b"".join(struct.pack("<23i", *(t[f] for f in FIELDS)) for t in things) + b"".join(n.encode("latin1")[:8].ljust(8, b"\0") for n in names)
    return out, sprites[known:]
