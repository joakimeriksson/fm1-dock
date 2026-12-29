#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""A VARIA tracker song (.hbk, tools/midi2hbk.py --layout varia) as a groove song (modules/lib/groove.h,
docs/GROOVE.md): clips shared between scenes, equal phrases at another pitch one clip and a transpose.

  tools/hbk2groove.py SONG.hbk -o SONG.grv.hbk [--module GROOVE] [--raw SONG.grv]

No module reads the result yet: it is not for VARIA, whose own song it would replace."""
import argparse
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hbdeploy as hd  # noqa: E402

T_MAGIC, G_MAGIC, Z_MAGIC = 0x31545256, 0x31565247, 0x315A5256
TRACKS, PITCHED, PATS, ROWS, ORDER = 5, 4, 64, 16, 128
CLIPS, SCENES, CHAIN, LOOPS, TIMES = 255, 64, 128, 4, 16
T_SIZE = 8 + PATS + ORDER + PATS * ROWS * TRACKS * 8
G_SIZE = 24 + LOOPS * 4 + CHAIN * 4 + SCENES * 16 + CLIPS * 64
GM16 = bytes([36, 38, 39, 42, 46, 49, 41, 45, 48, 37, 56, 51, 54, 70, 75, 76])   # (groove.c GM16)
BANK, MAX_BANKS, FIRST = 8176, 2, 10


def zpack(b):
    z, i = bytearray(struct.pack("<II", Z_MAGIC, len(b))), 0
    while i < len(b):
        if b[i]:
            z.append(b[i]); i += 1
            continue
        j = i
        while j < len(b) and not b[j] and j - i < 255:
            j += 1
        z += bytes([0, j - i]); i = j
    return bytes(z)


def zunpack(z):
    magic, n = struct.unpack_from("<II", z)
    if magic != Z_MAGIC:
        raise SystemExit("not a packed song (VRZ1)")
    o, i = bytearray(), 8
    while i < len(z):
        if z[i]:
            o.append(z[i]); i += 1
        elif i + 1 < len(z):
            o += bytes(z[i + 1]); i += 2
        else:
            raise SystemExit("the song is cut short")
    if len(o) != n:
        raise SystemExit("the song's length is wrong")
    return bytes(o)


def read_hbk(path):
    banks = sorted((e["idx"], e["data"]) for e in hd.hbk_unpack(Path(path).read_bytes()) if FIRST <= e["idx"] < FIRST + MAX_BANKS)
    if not banks:
        raise SystemExit("no song in the file (banks 10..11)")
    return zunpack(b"".join(d for _, d in banks))


def split(song, p, t):
    """pattern p's track t: its 64 bytes of notes, its 64 of FX"""
    at = 8 + PATS + ORDER + p * ROWS * TRACKS * 8
    cells = [song[at + (r * TRACKS + t) * 8:][:8] for r in range(ROWS)]
    return b"".join(c[:4] for c in cells), b"".join(c[4:] for c in cells)


def shift(notes, by):
    return bytes(v + by if i % 4 < 3 and 0 < v < 128 else v for i, v in enumerate(notes))


def convert(song):
    if len(song) != T_SIZE or struct.unpack_from("<I", song)[0] != T_MAGIC:
        raise SystemExit("not a VARIA tracker song (VRT1)")
    bpm, n_order = song[4], song[5]
    lens, order = song[8:8 + PATS], list(song[8 + PATS:8 + PATS + n_order])
    clips, known = [], {}

    def clip(key, data):
        if key not in known:
            if len(clips) == CLIPS:
                raise SystemExit(f"more than {CLIPS} clips: the song does not fit")
            clips.append(data)
            known[key] = len(clips)
        return known[key]

    scenes, where = [], {}
    for p in order:
        if p in where:
            continue
        note, fx, semi = [], [], []
        for t in range(TRACKS):
            n, f = split(song, p, t)
            if any(128 <= n[i] < 255 for i in range(0, 64, 4)):
                raise SystemExit("a note past 127: not a song of the tracker's")
            by = 0
            first = next((v for i, v in enumerate(n) if i % 4 < 3 and 0 < v < 128), None)
            if not any(n):
                i = 0
            elif t < PITCHED and first is not None:   # equal when each note is as far from the first
                key = ("p", tuple(("n", v - first) if k % 4 < 3 and 0 < v < 128 else v for k, v in enumerate(n)))
                i = clip(key, n)
                by = first - next(v for k, v in enumerate(clips[i - 1]) if k % 4 < 3 and 0 < v < 128)
                assert shift(clips[i - 1], by) == n
            else:
                i = clip(("d", n), n)
            note.append(i)
            fx.append(clip(("f", f), f) if any(f) else 0)
            if t < PITCHED:
                semi.append(by)
        s = struct.pack("<5B5B4bBx", *note, *fx, *semi, lens[p])
        if s not in scenes:
            scenes.append(s)
        where[p] = scenes.index(s)
    # the chain: a scene again at once is the same entry, played once more
    chain = []
    for p in order:
        if chain and chain[-1][0] == where[p] and chain[-1][1] < TIMES and len(chain) > 1:
            chain[-1][1] += 1
        else:
            chain.append([where[p], 1])
    empty = struct.pack("<14xBx", ROWS)
    out = struct.pack("<IBBBB", G_MAGIC, bpm, len(chain), 0, 100) + GM16 + bytes(LOOPS * 4)   # (100: the tracker's)
    out += b"".join(struct.pack("<BBBx", s, n, 0) for s, n in chain) + bytes(4 * (CHAIN - len(chain)))
    out += b"".join(scenes) + empty * (SCENES - len(scenes))
    out += b"".join(clips) + bytes(64 * (CLIPS - len(clips)))
    assert len(out) == G_SIZE
    kinds = [k[0] for k in known]
    return out, dict(scenes=len(scenes), chain=len(chain), notes=len(kinds) - kinds.count("f"), fx=kinds.count("f"))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("song")
    ap.add_argument("-o", required=True, help="the .hbk to write")
    ap.add_argument("--module", default="GROOVE", help="the module the .hbk is for")
    ap.add_argument("--raw", help="the song as it is in RAM (gr_song_t), too")
    a = ap.parse_args()
    out, st = convert(read_hbk(a.song))
    z = zpack(out)
    banks = [z[i:i + BANK] for i in range(0, len(z), BANK)]
    if len(banks) > MAX_BANKS:
        raise SystemExit(f"{len(z)} bytes packed: more than {MAX_BANKS} banks")
    Path(a.o).write_bytes(hd.hbk_pack([dict(name=a.module, idx=FIRST + i, version=0, data=b) for i, b in enumerate(banks)]))
    if a.raw:
        Path(a.raw).write_bytes(out)
    print(f"{a.o}: {st['scenes']} scenes, {st['chain']} entries, {st['notes']} note + {st['fx']} FX clips of {CLIPS}; "
          f"RAM {len(out)} (tracker {T_SIZE}), flash {len(z)}")


if __name__ == "__main__":
    main()
