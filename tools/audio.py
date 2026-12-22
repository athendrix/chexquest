"""Turn a WAD's sounds into WAV files and its music (MUS or MIDI) into Opus, played with a
soundfont by fluidsynth. Without fluidsynth, ffmpeg or a soundfont the game has no music."""
import concurrent.futures, hashlib, os, re, shutil, struct, subprocess, tempfile

TRACKS = 18  # title, fifteen levels (five and five again if a game has only those), end of level, end of game

def sfx_names():
    src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../engine/doom/sounds.c")).read()
    body = src[src.index("S_sfx[] ="):]
    return [(m[1].lower(), (m[2] or "")) for m in re.finditer(r'SOUND(?:_LINK)?\s*\("(\w+)"\s*,\s*\d+\s*(?:,\s*sfx_(\w+))?', body)]

def from_wav(b):
    """a WAV file -> Doom's own sound format (8 bits, mono), or nothing if it isn't plain samples"""
    import io, wave
    import numpy as np
    try:
        with wave.open(io.BytesIO(b)) as w:
            c, width, rate, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes(); raw = w.readframes(n)
    except (wave.Error, EOFError): return b""
    if width not in (1, 2) or not 0 < rate < 65536 or len(raw) > 32 << 20: return b""
    a = np.frombuffer(raw[:len(raw) // (width * c) * width * c], "<i2" if width == 2 else np.uint8).astype(float).reshape(-1, c).mean(1)
    if width == 2: a = a / 256 + 128
    pcm = np.clip(a.round(), 0, 255).astype(np.uint8).tobytes()
    return b"\x03\0" + struct.pack("<HI", rate, len(pcm) + 32) + b"\x80" * 16 + pcm + b"\x80" * 16

def varlen(n):
    out = [n & 127]
    while n > 127: n >>= 7; out.append(n & 127 | 128)
    return bytes(reversed(out))

def mus_to_midi(b):
    """-> (MIDI file, seconds)"""
    if b[:4] == b"MThd": return b, None
    if b[:4] != b"MUS\x1a": raise ValueError("neither MUS nor MIDI")
    length, start = struct.unpack_from("<HH", b, 4)
    p, end, wait, total = start, min(len(b), start + length), 0, 0
    vol, out = [100] * 16, bytearray()
    ctl = {1: 0, 2: 1, 3: 7, 4: 10, 5: 11, 6: 91, 7: 93, 8: 64, 9: 67}; sysev = {10: 120, 11: 123, 12: 126, 13: 127, 14: 121}
    chan = lambda c: 9 if c == 15 else c + (c >= 9)
    def put(*ev):
        nonlocal wait
        out.extend(varlen(wait) + bytes(ev)); wait = 0
    while p < end:
        e = b[p]; p += 1; kind, c = e >> 4 & 7, chan(e & 15)
        if kind == 0: put(0x80 | c, b[p] & 127, 0); p += 1
        elif kind == 1:
            n = b[p]; p += 1
            if n & 128: vol[c] = b[p] & 127; p += 1
            put(0x90 | c, n & 127, vol[c])
        elif kind == 2: v = b[p] * 64; p += 1; put(0xE0 | c, v & 127, v >> 7 & 127)
        elif kind == 3:
            if b[p] in sysev: put(0xB0 | c, sysev[b[p]], 0)
            p += 1
        elif kind == 4:
            n, v = b[p], min(b[p + 1], 127); p += 2
            if n == 0: put(0xC0 | c, v)
            elif n in ctl: put(0xB0 | c, ctl[n], v)
        elif kind == 6: break
        if e & 128:
            t = 0
            while True:
                x = b[p]; p += 1; t = t << 7 | x & 127
                if not x & 128: break
            wait += t; total += t
    put(0xFF, 0x2F, 0)
    head = struct.pack(">4sIHHH", b"MThd", 6, 0, 1, 70)  # 140 ticks a second: 70 to the beat at 120 bpm
    return head + struct.pack(">4sI", b"MTrk", len(out)) + bytes(out), total / 140

def render(job):
    midi, seconds, font, path = job
    with tempfile.TemporaryDirectory() as d:
        m, w = os.path.join(d, "a.mid"), os.path.join(d, "a.wav")
        open(m, "wb").write(midi)
        subprocess.run(["fluidsynth", "-ni", "-q", "-g", "0.35", "-r", "48000", "-F", w, font, m], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        cut = ["-t", f"{seconds:.3f}"] if seconds and seconds > 1 else []
        subprocess.run(["ffmpeg", "-nostdin", "-loglevel", "error", "-y", "-i", w, *cut, "-map_metadata", "-1", "-c:a", "libopus", "-b:a", "72k", path], check=True)

def build(lumps, out, name, font):
    d = {}
    for n, b in lumps: d[n] = b
    sfxdir, musdir = os.path.join(out, "sfx"), os.path.join(out, "music")
    os.makedirs(sfxdir, exist_ok=True); os.makedirs(musdir, exist_ok=True)
    files, nsound = [], 0
    for n, link in sfx_names():
        b = d.get("DS" + n.upper()) or d.get("DS" + link.upper(), b"")
        if b[:4] == b"RIFF": b = from_wav(b)
        if len(b) < 48 or b[:2] != b"\x03\0": files.append(""); continue
        rate, count = struct.unpack_from("<HI", b, 2)
        pcm = b[8:8 + count][16:-16] if count > 64 else b[8:8 + count]
        f = hashlib.sha256(pcm + b[2:4]).hexdigest()[:12]; files.append(f); nsound += 1
        if not 8000 <= rate <= 48000 or not pcm: files[-1] = ""; continue
        pcm += b"\0" * (len(pcm) & 1)
        open(os.path.join(sfxdir, f + ".wav"), "wb").write(b"RIFF" + struct.pack("<I4s4sIHHIIHH4sI", 36 + len(pcm), b"WAVE", b"fmt ", 16, 1, 1, rate, rate, 1, 8, b"data", len(pcm)) + pcm)
    music, jobs = [""] * TRACKS, []
    own = "D_E2M1" in d and "D_E3M1" in d and name == "cq3"
    level = [f"E{i // 5 + 1 if own else 1}M{i % 5 + 1}" for i in range(15)]
    for i, t in enumerate(["INTRO", *level, "INTER", "VICTOR"]):
        b = d.get("D_" + t)
        if not b or not font: continue
        try: midi, secs = mus_to_midi(b)
        except (ValueError, IndexError): continue
        f = hashlib.sha256(midi).hexdigest()[:12]; music[i] = f
        path = os.path.join(musdir, f + ".opus")
        if not os.path.exists(path): jobs.append((midi, secs, font, path))
    jobs = list({j[3]: j for j in jobs}.values())
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as ex: list(ex.map(render, jobs))
    enc = lambda f: f.encode().ljust(16, b"\0")
    open(os.path.join(out, name + ".snd"), "wb").write(struct.pack("<4sii", b"CQS1", len(files), TRACKS) + b"".join(map(enc, files + music)))
    return f"{nsound} sounds, {sum(map(bool, music))} music tracks"

def usable_font(path):
    if not path: return None
    missing = [t for t in ("fluidsynth", "ffmpeg") if not shutil.which(t)]
    if missing: print("no music: please install " + " and ".join(missing)); return None
    return path
