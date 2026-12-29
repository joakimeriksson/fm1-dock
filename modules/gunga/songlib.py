#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""What GUNGA's songs are written with (make_*.py): clips, scenes, and the song they make (a
gr_song_t, modules/lib/groove.h)."""
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "tools"))
import hbdeploy as hd  # noqa: E402
import hbk2groove as g  # noqa: E402

OFF, PC, SWG, SLD, HITS = 255, 128, 130, 131, 254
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


def drums(**v):                                  # an instrument's 16 rows: x a hit, X an accent on the row, o a soft one
    o = bytearray(64)
    for name, line in v.items():
        for r, c in enumerate(line):
            if c in "xXo":                       # (a row has one velocity: X's before x's before o's; 0 the song's)
                m = o[r * 4 + 1] | o[r * 4 + 2] << 8 | 1 << D[name]
                was = o[r * 4 + 3] if m & (m - 1) else 50
                o[r * 4:r * 4 + 4] = bytes([HITS, m & 255, m >> 8, 115 if c == "X" or was == 115 else 50 if c == "o" and was == 50 else 0])
    return clip(bytes(o))


scenes = []


def scene(note, f, semi=(0, 0, 0, 0), n=16):
    scenes.append(struct.pack("<5B5B4bBx", *note, *f, *semi, n))
    return len(scenes) - 1


def song(bpm, chain, loops=()):                  # chain: (scene, times, mutes); loops: (first, last, times)
    out = struct.pack("<IBBBB", g.G_MAGIC, bpm, len(chain), len(loops), 90) + g.GM16
    out += b"".join(struct.pack("<BBBx", *x) for x in loops) + bytes(4 * (g.LOOPS - len(loops)))
    out += b"".join(struct.pack("<BBBx", *e) for e in chain) + bytes(4 * (g.CHAIN - len(chain)))
    out += b"".join(scenes) + struct.pack("<14xBx", 16) * (g.SCENES - len(scenes))
    out += b"".join(clips) + bytes(64 * (g.CLIPS - len(clips)))
    assert len(out) == g.G_SIZE
    return out


def first_song(out, by):                         # as the module's own first song: gr_default_song.h
    z = g.zpack(out)
    rows = "\n".join("    " + " ".join(f"{b}," for b in z[i:i + 24]) for i in range(0, len(z), 24))
    (HERE / "gr_default_song.h").write_text(
        f"/* SPDX-License-Identifier: GPL-3.0-only */\n/* GUNGA's first song ({by} writes this; do not edit) */\n"
        f"static const uint8_t gr_default_song[{len(z)}] = {{\n{rows}\n}};\n")
    return len(z)


def write_hbk(out, name):                        # for `tools/dock.py bank-put`: as SAVE keeps it (pack.c: banks 1, 2)
    z = g.zpack(out)
    banks = [z[i:i + g.BANK] for i in range(0, len(z), g.BANK)]
    assert len(banks) <= g.MAX_BANKS
    (HERE / "songs").mkdir(exist_ok=True)
    (HERE / "songs" / name).write_bytes(hd.hbk_pack([dict(name="GUNGA", idx=1 + i, version=0, data=b)
                                                     for i, b in enumerate(banks)]))
    print(f"songs/{name}: {len(clips)} clips, {len(scenes)} scenes, {len(z)} bytes packed")
