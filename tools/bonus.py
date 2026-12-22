"""The bonus quest: level layouts from the player's own DOOM.WAD, dressed in Chex Quest's art.
Nothing from that file but the maps is used. The names are ours."""
NAMES = [
    "Sticky Hangar", "Goo Pumps", "Slippery Refinery", "Gurgle Control", "Bubble Lab", "Main Splash", "Slime Sorting", "Twin Towers of Goo", "Hidden Snack Bar",
    "Moonbase Mix-up", "Crate Maze", "Green Works", "Wobbly Deck", "Command Kitchen", "Hall of Drips", "Overflow Plant", "The Big Wobble", "Lost Lunchroom",
    "Goo Garden", "Slime Slopes", "Puddle Plaza", "House of Hiccups", "Squishy Cellar", "Orange Canyon", "Riddle Gates", "The Giant Blob", "Upside-down Hangar",
    "Bounce Bridge", "Perfect Puddles", "Splash Rivals", "Tangled Vines", "Against the Goo", "Marble Muddle", "Slime Fountain", "The Last Drop", "Secret Swamp"]
SECRET_FROM = {1: 3, 2: 5, 3: 6, 4: 2}   # which level hides the way to the ninth
SECRET_BACK = {1: 4, 2: 6, 3: 7, 4: 3}   # and where the ninth returns to

def levels(maps):
    """-> [(episode, map, next, secret next, name)]; level numbers start at 1, next 0 = the end"""
    found = [(e, m) for e in range(1, 5) for m in range(1, 10) if f"E{e}M{m}" in maps]
    at = {em: i + 1 for i, em in enumerate(found)}
    out = []
    for e, m in found:
        nxt = at.get((e, SECRET_BACK[e]) if m == 9 else (e + 1, 1) if m == 8 else (e, m + 1), 0)
        out.append((e, m, nxt, at.get((e, 9), nxt) if m == SECRET_FROM[e] else nxt, NAMES[(e - 1) * 9 + m - 1]))
    return out
