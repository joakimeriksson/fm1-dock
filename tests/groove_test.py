#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The groove song (modules/lib/groove.c) against the tracker (tracker.c): each of VARIA's songs, converted by
tools/hbk2groove.py, must give the same notes, FX, ticks and MIDI on the same frames, past the song's end and round,
on its own clock and by MIDI clock; so must songs made at random (repeats, swing, OFFs, odd lengths, setups: what
those five do not do). Then groove.c's own parts: times, loops, mutes, transpose, a scene queued."""
import random
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import hbk2groove as g  # noqa: E402

tmp = Path(tempfile.mkdtemp())
CC = ["gcc", "-O1", "-g", "-w", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-I", str(ROOT / "firmware/dock"),
      "-I", str(ROOT / "firmware/hal"), "-I", str(ROOT / "modules/lib"),
      "-DTR_TRACKS=5u", "-DTR_PATS=64u", "-DTR_FX=2u", "-DTR_WORDS=0u", "-DTR_MAGIC=0x31545256u"]
subprocess.run(CC + ["-DUSE_TRACKER", str(ROOT / "tests/groove_host.c"), "-o", str(tmp / "tr")], check=True)
subprocess.run(CC + [str(ROOT / "tests/groove_host.c"), "-o", str(tmp / "gr")], check=True)


def play(exe, song, blocks, ext=0, script=""):
    (tmp / "song").write_bytes(song)
    r = subprocess.run([str(tmp / exe), str(tmp / "song"), str(blocks), str(ext), script], capture_output=True, text=True)
    assert r.returncode == 0, (r.returncode, r.stderr[-800:])
    return r.stdout


songs = sorted((ROOT / "modules/varia/songs").glob("*.hbk"))
assert songs
for f in songs:
    old = g.read_hbk(f)
    new, st = g.convert(old)
    rows = sum(old[8 + p] for p in old[72:72 + old[5]])
    own = int(rows * 15 / old[4] * 44100 / 256 * 1.3)            # 1.3 times through
    ext = int(rows * 6 * 4 * 1.3)
    for clock, blocks in ((0, own), (1, ext)):
        a, b = play("tr", old, blocks, clock), play("gr", new, blocks, clock)
        assert a.count(" N ") > 500, f.name
        if a != b:
            la, lb = a.splitlines(), b.splitlines()
            i = next((i for i, (x, y) in enumerate(zip(la, lb)) if x != y), min(len(la), len(lb)))
            sys.exit(f"{f.name}: clock {clock}: line {i}: tracker {la[i:i + 1]}, groove {lb[i:i + 1]}")
        n = a.count("\n")
        print(f"ok {f.stem:15} {'MIDI clock' if clock else 'own clock '} {n:6} events the same", end="")
        print("" if clock else f"   {st}, flash {len(g.zpack(new))}")


# songs at random
def rand_song(r):
    pats = r.randint(2, 12)
    lens = [r.choice([16, 16, 16, 12, 7, 5, 1]) for _ in range(64)]
    order = [r.randrange(pats) for _ in range(r.randint(1, 20))]
    body = bytearray(64 * 16 * 5 * 8)
    base = [r.randint(30, 80) for _ in range(5)]
    setup = r.random() < .5
    if setup:
        lens[0], order[0] = r.randint(1, 15), 0
    for p in range(pats):
        for i in range(16 * 5):
            c, t = bytearray(8), i % 5
            if r.random() < .35 and not (setup and p == 0):
                if r.random() < .15:
                    c[0] = 255
                else:
                    for k in range(r.choice([1, 1, 2, 3])):
                        c[k] = base[t] + r.randint(-20, 20)
                    c[3] = r.choice([0, 1, 90, 127])
            for k in (4, 6):
                if r.random() < .12:
                    c[k], c[k + 1] = r.choice([(74, r.randrange(128)), (128, r.randrange(64)), (129, r.randrange(7)),
                                               (130, r.choice([0, 50, 54, 58, 62, 63, 67, 75, 99])), (200, 3)])
            at = (p * 80 + i) * 8
            body[at:at + 8] = c
    return struct.pack("<IBBBB", g.T_MAGIC, r.randint(40, 240), len(order), 255, 0) + bytes(lens) + \
        bytes(order + [0] * (128 - len(order))) + bytes(body)


for seed in range(150):
    old = rand_song(random.Random(seed))
    new, _ = g.convert(old)
    for clock in (0, 1):
        a, b = play("tr", old, 2500, clock), play("gr", new, 2500, clock)
        if a != b:
            la, lb = a.splitlines(), b.splitlines()
            i = next((i for i, (x, y) in enumerate(zip(la, lb)) if x != y), min(len(la), len(lb)))
            sys.exit(f"random song {seed}, clock {clock}: line {i}: tracker {la[i:i + 1]}, groove {lb[i:i + 1]}")
print("ok 150 random songs, both clocks")


# groove.c's own parts: two one-note scenes on track 0, a drum on track 4
def song(chain, loops=(), semi=(0, 0), first=None, fx=None, drums=None, vel=100):
    c1 = first or bytes([60, 0, 0, 100]) + bytes(60)
    c2 = bytes([62, 0, 0, 100]) + bytes(60)
    dr = drums or bytes([36, 0, 0, 100]) + bytes(60)
    sc = [struct.pack("<5B5B4bBx", i + 1, 0, 0, 0, 3, 4 if fx and not i else 0, *[0] * 4, semi[i], 0, 0, 0, 16) for i in range(2)]
    o = struct.pack("<IBBBB", g.G_MAGIC, 120, len(chain), len(loops), vel) + g.GM16 + b"".join(struct.pack("<BBBx", *x) for x in loops)
    o += bytes(4 * (4 - len(loops))) + b"".join(struct.pack("<BBBx", *e) for e in chain) + bytes(4 * (128 - len(chain)))
    return o + b"".join(sc) + struct.pack("<14xBx", 16) * 62 + c1 + c2 + dr + (fx or bytes(64)) + bytes(64 * 251)


def rows(d):
    return b"".join(bytes(d.get(i, (0, 0, 0, 0))) for i in range(16))


def ons(txt, tr):
    return [int(x[3]) for x in (li.split() for li in txt.splitlines()) if x[1] == "N" and int(x[2]) == tr and x[4] != "0"]


def balanced(txt):
    on = set()
    for x in (li.split() for li in txt.splitlines()):
        if x[1] == "N":
            k = (x[2], x[3])
            if x[4] == "0":
                assert k in on, f"an off without its on: {x}"
                on.discard(k)
            else:
                on.add(k)
    return on


BAR = 344.6                                                      # blocks a scene at 120 BPM
n = lambda bars: int(BAR * bars - 20)                            # noqa: E731
assert ons(play("gr", song([(0, 3, 0), (1, 1, 0)]), n(5)), 0) == [60, 60, 60, 62, 60]
assert ons(play("gr", song([(0, 1, 0), (1, 1, 0)], [(0, 0, 3)]), n(5)), 0) == [60, 60, 60, 62, 60]
assert ons(play("gr", song([(0, 1, 0), (1, 1, 0)], [(0, 1, 2)]), n(5)), 0) == [60, 62, 60, 62, 60]
t = play("gr", song([(0, 1, 0), (1, 1, 1)]), n(3))
assert ons(t, 0) == [60, 60] and ons(t, 4) == [36, 36, 36]       # muted: no note, the drum goes on
t = play("gr", song([(0, 1, 0), (1, 1, 0)], semi=(5, -7)), n(2))
assert ons(t, 0) == [65, 55] and ons(t, 4) == [36, 36]
t = play("gr", song([(0, 1, 0)]), n(4), script=f"t{n(1.5)}:-5 s{n(3.5)}:0")
assert ons(t, 0) == [60, 60, 55, 55] and ons(t, 4) == [36] * 4   # at the scene's end, the drums not
assert not balanced(t)                                           # a note let go is the one struck
s = bytearray(song([(0, 1, 0), (1, 1, 0)], first=bytes(64), fx=rows({0: (74, 33, 0, 0)})))
s[24 + 16 + 512 + 14] = 4                                        # scene 0: four rows, only FX: a setup
s[24 + 16 + 512 + 4] = 0
t = play("gr", bytes(s), n(2), script="l1:1")
assert " F 0 74 33" in t and ons(t, 0) == [62, 62]               # a scene looped from a stop: the setup's FX first
t = play("gr", song([(0, 1, 0)]), n(4), script=f"q{n(1.5)}:1")
assert ons(t, 0) == [60, 60, 62, 62]
assert ons(play("gr", song([(0, 1, 0), (1, 1, 0)], semi=(120, 0)), n(2)), 0) == [62]   # above 127: not played
t = play("gr", song([(0, 1, 0), (1, 1, 0)]), n(5), script=f"q{n(.5)}:0 e{n(2.5)}:1")
assert ons(t, 0) == [60, 60, 60, 62, 60]                         # a scene round and round, then the song from entry 1


def notes(txt, tr):
    return [tuple(map(int, x[3:])) for x in (li.split() for li in txt.splitlines()) if x[1] == "N" and int(x[2]) == tr]


one = [(0, 1, 0)]
two = rows({0: (60, 0, 0, 0), 4: (63, 0, 0, 110), 8: (63, 0, 0, 0), 12: (255, 0, 0, 0)})
t = play("gr", song(one, first=two, vel=90), n(1))
assert notes(t, 0) == [(60, 90), (60, 0), (63, 110), (63, 0), (63, 90), (63, 0)]          # the song's velocity
t = play("gr", song(one, first=two, fx=rows({4: (131, 0, 0, 0), 8: (131, 0, 0, 0)}), vel=90), n(1))
assert notes(t, 0) == [(60, 90), (63, 110), (60, 0), (63, 0)]   # a slide: on before off; to the note held: it goes on
hits = rows({0: (254, 0b00001111, 0b00000100, 0), 2: (254, 1, 0, 127), 4: (255, 0, 0, 0)})
t = play("gr", song(one, drums=hits, vel=90), n(1))
assert notes(t, 4) == [(36, 90), (38, 90), (39, 90), (42, 90), (56, 90), (36, 0), (38, 0), (39, 0), (42, 0), (56, 0),
                       (36, 127), (36, 0)]
t = play("gr", song(one), n(4), script=f"m{n(1.5)}:1 m{n(2.5)}:0")
assert ons(t, 0) == [60, 60, 60] and ons(t, 4) == [36] * 4       # a live mute: at once, and back
assert notes(t, 0)[3] == (60, 0) and "Z ok" in play("gr", song(one, first=two), 1, script="z0:0")
print("ok times, loops, mutes, transpose, queue, slide, hits, velocity, live mute, packing")
