#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""GROOVEBOX's first song: writes gr_default_song.h (a gr_song_t, packed; modules/lib/groove.h). A minor, 126 BPM."""
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "tools"))
import hbk2groove as g  # noqa: E402

OFF, PC, SLD, HITS = 255, 128, 131, 254
clips, ids = [], {}


def clip(b):
    if not any(b):
        return 0
    if b not in ids:
        clips.append(b)
        ids[b] = len(clips)
    return ids[b]


def notes(rows):                                 # {row: (note | (notes), vel)}
    o = bytearray(64)
    for r, (n, v) in rows.items():
        n = n if isinstance(n, tuple) else (n,)
        o[r * 4:r * 4 + 4] = bytes(list(n) + [0] * (3 - len(n)) + [v])
    return clip(bytes(o))


def fx(rows):                                    # {row: [(number, value), ..2]}
    o = bytearray(64)
    for r, f in rows.items():
        for k, (c, v) in enumerate(f):
            o[r * 4 + 2 * k:r * 4 + 2 * k + 2] = bytes([c, v])
    return clip(bytes(o))


def acid(line):
    """'A1 A1^ A2/ - .': ^ an accent, / slid into, - held, . a rest -> the note clip and the rows slid into"""
    names = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}
    rows, slides, sound = {}, [], False
    for r, w in enumerate(line.split()):
        if w == "-":
            continue
        if w == ".":
            if sound:
                rows[r] = (OFF, 0)
            sound = False
            continue
        v = 0
        if "^" in w:
            v = 118
        if "/" in w:
            slides.append(r)
        w = w.strip("^/")
        rows[r] = (12 * (int(w[-1]) + 1) + names[w[0]] + (1 if "#" in w else 0), v)
        sound = True
    return notes(rows), slides


def sweep(slides, a, b):                         # CC 74 from a to b over the bar, with the line's slides
    return fx({r: [(74, a + (b - a) * r // 15)] + ([(SLD, 0)] if r in slides else []) for r in range(16)})


D = {"kick": 0, "snare": 1, "clap": 2, "ch": 3, "oh": 4, "cym": 5, "lt": 6, "mt": 7, "ht": 8, "rim": 9, "cow": 10}


def drums(**v):                                  # an instrument's 16 rows as a string: x a hit, X an accent on the row
    o = bytearray(64)
    for name, line in v.items():
        for r, c in enumerate(line):
            if c in "xX":
                m = o[r * 4 + 1] | o[r * 4 + 2] << 8 | 1 << D[name]
                o[r * 4:r * 4 + 4] = bytes([HITS, m & 255, m >> 8, 115 if c == "X" else o[r * 4 + 3]])
    return clip(bytes(o))


L1, S1 = acid("A1^ . A1 A2/ . A1 C2 - A1^ . G1 A1/ . E2^ D2/ C2/")
L2, S2 = acid("A1^ A1 . A2^ G2/ . A1 . C2^ . D2 E2/ . A1 G1 A1/")
L3, S3 = acid("A1^ . . . . . A1 . . . . . G1 . . .")

pluck = notes({r: (n, 78) for r, n in ((0, 69), (2, 76), (3, 72), (6, 69), (8, 79), (10, 76), (11, 72), (14, 74))})
answer = notes({0: (81, 84), 3: (79, 80), 6: (76, 80), 8: (OFF, 0), 10: (74, 78), 12: (72, 78), 14: (OFF, 0)})
am, fmaj = notes({0: ((57, 64, 72), 72)}), notes({0: ((53, 60, 69), 72)})
stabs = notes({r: ((57, 60, 64), 88) if k else (OFF, 0) for r, k in ((2, 1), (3, 0), (6, 1), (7, 0), (10, 1), (11, 0), (14, 1), (15, 0))})
hush = notes({0: (OFF, 0)})

four = drums(kick="x...x...x...x...")
beat = drums(kick="x...x...x...x...", oh="..x...x...x...x.")
full = drums(kick="x...x...x...x...", clap="....x.......x...", oh="..x...x...x...x.", ch="x..x.x.xx..x.x.x")
busy = drums(kick="x...x...x...x..x", clap="....x.......x...", oh="..x...x...x...x.", ch="xxxxxxxxxxxxxxxx", cow="...x..x....x..x.")
fill = drums(kick="x...x...x.x.xxxx", snare="....x..x.x.xXXXX", clap="....x.......x...", ch="x.x.x.x.x.x.x.x.")
hats = drums(ch="..x...x...x...x.", rim="...x..x....x....")

setup = [fx({0: [(PC, 0), (70, 0)] if t == 0 else [], 1: []}) for t in range(5)]
setup[0] = fx({0: [(70, 0), (71, 96)], 1: [(75, 84), (72, 40)], 2: [(76, 92), (74, 30)]})
setup[1] = fx({0: [(PC, 2)]})
setup[2] = fx({0: [(PC, 1)], 2: [(91, 40), (95, 60)], 3: [(92, 79)]})   # (3 x 79 = 237 ms: an eighth at 126)
setup[4] = fx({0: [(PC, 1)]})

scenes = []


def scene(note, f, semi=(0, 0, 0, 0), n=16):
    scenes.append(struct.pack("<5B5B4bBx", *note, *f, *semi, n))
    return len(scenes) - 1


Z = (0, 0, 0, 0)
P = scene([0] * 5, setup, n=4)
s_in = scene([L1, 0, 0, 0, four], [sweep(S1, 18, 30), 0, 0, 0, 0])
s_hat = scene([L1, 0, 0, 0, beat], [sweep(S1, 30, 46), 0, 0, 0, 0])
s_main = scene([L1, pluck, 0, 0, full], [sweep(S1, 46, 62), 0, 0, 0, 0])
s_f = scene([L1, pluck, 0, 0, full], [sweep(S1, 62, 50), 0, 0, 0, 0], (-4, -4, 0, 0))      # the same clips, on F
s_g = scene([L1, pluck, 0, 0, full], [sweep(S1, 50, 70), 0, 0, 0, 0], (-2, -2, 0, 0))      # on G
s_two = scene([L2, answer, stabs, 0, busy], [sweep(S2, 60, 84), 0, 0, 0, 0])
s_two_d = scene([L2, answer, stabs, 0, busy], [sweep(S2, 84, 66), 0, 0, 0, 0], (5, 5, 5, 0))   # on D
s_fill = scene([L2, 0, 0, 0, fill], [sweep(S2, 70, 100), 0, 0, 0, 0])
s_brk = scene([L3, pluck, am, 0, hats], [sweep([], 20, 40), 0, 0, 0, 0])
s_brk_f = scene([L3, pluck, fmaj, 0, hats], [sweep([], 40, 60), 0, 0, 0, 0], (-4, 0, 0, 0))
s_out = scene([L1, 0, hush, 0, beat], [sweep(S1, 44, 20), 0, 0, 0, 0])

chain = [(P, 1, 0), (s_in, 2, 0), (s_hat, 2, 0), (s_main, 2, 0), (s_f, 1, 0), (s_g, 1, 0), (s_main, 2, 0), (s_f, 1, 0),
         (s_fill, 1, 0), (s_two, 2, 0), (s_two_d, 2, 0), (s_two, 1, 0), (s_fill, 1, 0), (s_brk, 2, 0), (s_brk_f, 2, 0),
         (s_brk, 1, 0), (s_fill, 1, 0), (s_main, 2, 0), (s_two_d, 1, 0), (s_two, 1, 0), (s_out, 2, 0)]

out = struct.pack("<IBBBB", g.G_MAGIC, 126, len(chain), 0, 90) + g.GM16 + bytes(4 * g.LOOPS)
out += b"".join(struct.pack("<BBBx", *e) for e in chain) + bytes(4 * (g.CHAIN - len(chain)))
out += b"".join(scenes) + struct.pack("<14xBx", 16) * (g.SCENES - len(scenes))
out += b"".join(clips) + bytes(64 * (g.CLIPS - len(clips)))
assert len(out) == g.G_SIZE
z = g.zpack(out)
rows = "\n".join("    " + " ".join(f"{b}," for b in z[i:i + 24]) for i in range(0, len(z), 24))
(HERE / "gr_default_song.h").write_text(
    "/* SPDX-License-Identifier: GPL-3.0-only */\n/* GROOVEBOX's first song (make_song.py writes this; do not edit) */\n"
    f"static const uint8_t gr_default_song[{len(z)}] = {{\n{rows}\n}};\n")
print(f"{len(clips)} clips, {len(scenes)} scenes, {sum(c[1] for c in chain) - 1} bars, {len(z)} bytes packed")
