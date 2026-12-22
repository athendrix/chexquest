"""The bonus quest: level layouts from the player's own DOOM.WAD (and add-ons made for it),
dressed in Chex Quest's art. Nothing from those files but the maps is used. The names are ours."""
import struct
NAMES = [
    "Sticky Hangar", "Goo Pumps", "Slippery Refinery", "Gurgle Control", "Bubble Lab", "Main Splash", "Slime Sorting", "Twin Towers of Goo", "Hidden Snack Bar",
    "Moonbase Mix-up", "Crate Maze", "Green Works", "Wobbly Deck", "Command Kitchen", "Hall of Drips", "Overflow Plant", "The Big Wobble", "Lost Lunchroom",
    "Goo Garden", "Slime Slopes", "Puddle Plaza", "House of Hiccups", "Squishy Cellar", "Orange Canyon", "Riddle Gates", "The Giant Blob", "Upside-down Hangar",
    "Bounce Bridge", "Perfect Puddles", "Splash Rivals", "Tangled Vines", "Against the Goo", "Marble Muddle", "Slime Fountain", "The Last Drop", "Secret Swamp",
    "Rumble Ridge", "Dizzy Depths", "Creaky Keep", "Cocoa Cavern", "Maze of Mop-ups", "Gloop Gorge", "Spiral Spill", "Queen of Goo", "Pocket Pantry",
    "Drain Pipe Derby", "Soggy Steps", "Leaky Lighthouse", "Murky Market", "Gummy Gears", "Fizzy Fortress", "Sludge Station", "Grand Finale Goo", "Cookie Cutter Caves"]
# add-ons bring a few textures of their own: what Chex Quest has that suits the same spot
STANDIN = {"FLMWAL01": "ROCKRED1", "SEWERWAL": "BROWNGRN", "SEWRWAL2": "BROWNGRN", "SEWRWAL3": "BROWNGRN", "SKY6": "SKY1", "SEWER-1": "FLOOR7_1"}

def restyle(m, tex, flats):
    """m: {lump: bytes}, changed so that every name exists in Chex Quest"""
    up = lambda b: b.split(b"\0")[0].decode("latin1").upper()
    def fix(data, size, at, known, last):
        b = bytearray(data)
        for o in range(0, len(b) - size + 1, size):
            for k in at:
                n = up(bytes(b[o + k:o + k + 8]))
                if n == "-" or n in known: continue
                s = STANDIN.get(n, last); b[o + k:o + k + 8] = (s if s in known else last).encode().ljust(8, b"\0")
        return bytes(b)
    m["SIDEDEFS"] = fix(m["SIDEDEFS"], 30, (4, 12, 20), tex, "GRAY1")
    m["SECTORS"] = fix(m["SECTORS"], 26, (4, 12), flats, "FLOOR0_1")
    return m

def has_secret_exit(m):
    l = m["LINEDEFS"]; return any(struct.unpack_from("<H", l, o + 6)[0] in (51, 124) for o in range(0, len(l) - 13, 14))

def levels(maps):
    """maps: {name: {lump: bytes}} -> [(episode, map, next, secret next, name)]; levels count from 1, next 0 = the end"""
    found = [(e, m) for e in range(1, 7) for m in range(1, 10) if f"E{e}M{m}" in maps]
    at = {em: i + 1 for i, em in enumerate(found)}
    hides = {e: next((m for m in range(1, 8) if (e, m) in at and has_secret_exit(maps[f"E{e}M{m}"])), 0) for e in range(1, 7)}
    out = []
    for e, m in found:
        later = [k for k in found if k > (e, m) and k[1] != 9]
        nxt = at.get((e, hides[e] + 1) if m == 9 else later[0] if later else None, 0)
        out.append((e, m, nxt, at.get((e, 9), nxt) if m == hides[e] else nxt, NAMES[(e - 1) * 9 + m - 1]))
    return out

