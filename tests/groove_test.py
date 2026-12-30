#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The groove song (modules/lib/groove.c) against the tracker (tracker.c): each of VARIA's songs, converted by
tools/hbk2groove.py, must give the same notes, FX, ticks and MIDI on the same frames, past the song's end and round,
on its own clock and by MIDI clock; so must songs made at random (repeats, swing, OFFs, odd lengths, setups: what
those five do not do). Then groove.c's own parts: times, loops, mutes, transpose, a scene queued; keys written into the
clips as it plays (gr_key), clips emptied."""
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


# ---- writing: keys at a time in rows (own clock, 120 BPM: a row is 21.53 blocks, the first at block 0)
ROW = 44100 * 60 / 120 / 4 / 256


def key(row, note, vel=80, tr=0):
    return f"k{round(row * ROW)}:{tr << 16 | note << 8 | vel} "


def take(s, script, bars=2, show=((0, 0),)):
    """the script played, then the clips shown: (the events, {(scene, track): (id, uses, {row: bytes})}, key answers)"""
    last = n(bars)
    t = play("gr", s, last + 1, script=script + " ".join(f"d{last}:{a << 8 | b}" for a, b in show))
    c = {}
    for x in (li.split() for li in t.splitlines()):
        if x[1] == "C":
            c[int(x[2]), int(x[3])] = (int(x[4]), int(x[5]), {int(k): tuple(map(int, v.split(","))) for k, v in
                                                            (w.split(":") for w in x[6:])})
    return t, c, [int(x.split()[2]) for x in t.splitlines() if " K " in x or " E " in x]


NO, OK, FULL, SETUP, RANGE = range(5)
none = bytes(64)
OFFR = (255, 0, 0, 0)
# the nearest row: a little late the row played, a little early the next; the last key up writes the OFF
_, c, a = take(song(one, first=none), key(4.3, 60) + key(6.2, 60, 0) + key(7.7, 64, 99) + key(9.8, 64, 0))
assert a == [OK] * 4 and c[0, 0] == (1, 1, {4: (60, 0, 0, 80), 6: OFFR, 8: (64, 0, 0, 99), 10: OFFR}), c
_, c, _ = take(song(one, first=none), key(4.1, 60) + key(4.3, 60, 0))
assert c[0, 0][2] == {4: (60, 0, 0, 80), 5: OFFR}                # a short one is a row long
_, c, _ = take(song(one, first=none), key(15.7, 60) + key(18.1, 60, 0))
assert c[0, 0][2] == {0: (60, 0, 0, 80), 2: OFFR}                # early for the bar: its first row, the next time round
# a key early is not struck again by its own row, and is by the next pass; one late sounds from the next pass
t, _, _ = take(song(one, first=none), key(7.7, 64) + key(9.8, 64, 0) + f"s{n(1.95)}:0 ", 2)
assert [int(x.split()[0]) // 256 for x in t.splitlines() if x.split()[1:4] == ["N", "0", "64"] and x.split()[4] != "0"] == [round(24 * ROW - .5)]
assert not balanced(t)
t, _, _ = take(song(one, first=rows({0: (60, 0, 0, 0)})), key(7.7, 60) + key(9.8, 60, 0), 1)
assert notes(t, 0) == [(60, 100)]                                # the one it held is the key's now: not cut under it
# over what is there: a chord from three keys, the oldest out for a fourth; an OFF only on an empty row
_, c, _ = take(song(one, first=rows({4: (50, 0, 0, 90), 6: (52, 0, 0, 0)})), key(4, 60) + key(4.1, 64) + key(6, 60, 0) + key(6.1, 64, 0))
assert c[0, 0][2] == {4: (50, 60, 64, 80), 6: (52, 0, 0, 0)}
_, c, _ = take(song(one, first=rows({4: (50, 52, 55, 90)})), key(4.1, 60) + key(4.1, 52))
assert c[0, 0][2] == {4: (52, 55, 60, 80)}
_, c, _ = take(song(one, first=rows({5: OFFR, 6: OFFR, 12: OFFR})), key(4, 60) + key(8, 60, 0))
assert c[0, 0][2] == {4: (60, 0, 0, 80), 8: OFFR, 12: OFFR}      # an old OFF under the key held is gone
_, c, _ = take(song(one, first=none), key(4, 60) + key(21, 60, 0))
assert c[0, 0][2] == {4: (60, 0, 0, 80)}                         # held past a bar: it rings on
_, c, a = take(song(one, first=none), key(4, 60) + f"x{round(5 * ROW)}:0 " + key(8, 60, 0))
assert a == [OK, NO] and c[0, 0][2] == {4: (60, 0, 0, 80)}       # the take over: nothing more
# transposed: what is stored plays back as it was played
s = song(one, first=none, semi=(5, 0))
t, c, _ = take(s, "t0:-2 " + key(4, 63) + key(6, 63, 0), 2)
assert c[0, 0][2] == {4: (60, 0, 0, 80), 6: OFFR} and ons(t, 0) == [63], (c, ons(t, 0))
_, c, a = take(song(one, first=none, semi=(100, 0)), key(4, 60))
assert a == [RANGE] and not c[0, 0][2]
# the drums: hits, over hits and over plain notes; no OFF; one that is no drum of the song's is not written
_, c, a = take(song(one, drums=rows({0: (36, 0, 0, 100), 4: (254, 1, 0, 0)})),
               key(0.1, 42, tr=4) + key(4, 49, 120, 4) + key(5.9, 49, 0, 4) + key(8, 20, tr=4), show=((0, 4), (1, 4)))
assert a == [OK, OK, NO, RANGE] and c[0, 4][2] == {0: (254, 9, 0, 80), 4: (254, 33, 0, 120)}, c
t, _, _ = take(song(one, drums=none), key(3.7, 38, tr=4) + key(3.8, 42, tr=4), 2)
assert ons(t, 4) == [38, 42]                                     # early, both: not struck twice
# a clip two scenes play (the drums' in both of song()'s): this scene gets its own, the other keeps the old
assert c[0, 4][0] != 3 and c[0, 4][1] == 1 and c[1, 4] == (3, 1, {0: (36, 0, 0, 100), 4: (254, 1, 0, 0)})
s = bytearray(song(one))
s[552] = 0                                                       # no clip on the track: one is started
_, c, a = take(bytes(s), key(4, 60))
assert a == [OK] and c[0, 0] == (1, 1, {4: (60, 0, 0, 80)}), c
# emptied: a scene's own clip is cleared, a shared one left to the other scene
_, c, a = take(song(one), "c10:0 c10:4 ", show=((0, 0), (0, 4), (1, 4)))
assert a == [OK, OK] and c[0, 0] == (1, 1, {}) and c[0, 4][1:] == (1, {}) and c[1, 4][:2] == (3, 1) and c[1, 4][2], c
# no clip free: nothing changes
s = bytearray(song(one))
used = iter(i for i in range(4, 256))
for sc in range(2, 64):
    for sl in range(10):
        s[552 + sc * 16 + sl] = next(used, 255)
_, c, a = take(bytes(s), key(4, 42, tr=4) + "c100:4 ", show=((0, 4), (1, 4)))
assert a == [FULL, FULL] and c[0, 4] == c[1, 4] == (3, 2, {0: (36, 0, 0, 100)}), (a, c)
# the setup scene is not written in, and stopped nothing is
s = bytearray(song([(0, 1, 0), (1, 1, 0)], first=none, fx=rows({0: (74, 33, 0, 0)})))
s[552 + 14], s[552 + 4] = 4, 0
_, c, a = take(bytes(s), "l0:0 " + key(1, 60) + "c30:0 ")
assert a == [SETUP, SETUP] and not c[0, 0][2]
_, _, a = take(song(one, first=none), "s20:0 " + key(4, 60) + key(6, 60, 0))
assert a == [NO, NO]
def sounding(txt):
    """what the parts still hold at the end: the groove's notes and the keys, as a synth hears them"""
    on = set()
    for x in (li.split() for li in txt.splitlines()):
        if x[1] in "NK":
            k = tuple(x[-3:-1])
            on.add(k) if x[-1] != "0" else on.discard(k)
    return on


# keys at random, every track, with scenes queued and transposes: every note let go, every clip still sound
for seed in range(60):
    r = random.Random(seed)
    sc, at_, down = "", 0, []
    for _ in range(120):
        at_ += r.choice([0, 1, 3, 8, 20])
        if down and r.random() < .5:
            tr, nn = down.pop(r.randrange(len(down)))
            sc += f"k{at_}:{tr << 16 | nn << 8} "
        elif r.random() < .85:
            tr = r.randrange(5)
            nn = r.choice([36, 38, 42, 46]) if tr == 4 else r.randint(30, 90)
            down.append((tr, nn))
            sc += f"k{at_}:{tr << 16 | nn << 8 | r.randint(1, 127)} "
        else:
            sc += r.choice([f"q{at_}:{r.randrange(2)} ", f"t{at_}:{r.randint(-12, 12)} ", f"m{at_}:{r.randrange(32)} ",
                            f"c{at_}:{r.randrange(2) << 8 | r.randrange(5)} "])
    sc += "".join(f"k{at_ + 100}:{tr << 16 | nn << 8} " for tr, nn in down)
    t = play("gr", song([(0, 2, 0), (1, 1, 0)], semi=(3, -4)), at_ + 420, script=sc + f"s{at_ + 400}:0 z{at_ + 410}:0")
    assert t.count(" K 1 ") > 20 and not sounding(t) and "Z ok" in t, (seed, sounding(t))
print("ok writing: nearest row, OFFs, chords, transpose, drums, shared clips copied, emptied, full, setup, 60 takes at random")

# Internal start is deliberately opt-in. FX 132 on the setup row is metadata,
# independent of the instrument mask. Both transports must agree including
# external clock start, loop boundaries and song conversion.
def transport_fixture(bpm, fine, length=8):
    raw = bytearray(g.T_SIZE)
    struct.pack_into("<IBBBB", raw, 0, g.T_MAGIC, bpm, 2, 255, 0)
    raw[8:72] = bytes([length] + [16] * 63)
    raw[72:74] = bytes([0, 1])
    raw[204:206] = bytes([128, 2])  # track 0 PC, before first note
    if fine is not None:
        raw[228:230] = bytes([132, fine])
    raw[840:844] = bytes([60, 0, 0, 110])
    return bytes(raw)


for whole, fraction in ((127, 40), (110, 0), (137, 93), (240, 99), (40, 1),
                        (120, None), (120, 100), (120, 255)):
    packed = transport_fixture(whole, fraction)
    converted, _ = g.convert(packed)
    for external in (0, 1):
        output = play("tr", packed, 4000, external)
        assert output == play("gr", converted, 4000, external)
        lines = output.splitlines()
        hits = [int(l.split()[0]) for l in lines if l.endswith(" N 0 60 110")]
        assert hits and lines.index("0 F 0 128 2") < lines.index(f"{hits[0]} N 0 60 110")
        assert not any(" F 3 132 " in l for l in lines)
        if external:
            assert hits[0] == 0 and hits[1] == 16 * 6 * 4 * 256
        else:
            tagged = fraction is not None and fraction < 100
            delta = fraction if tagged and whole < 240 else 0
            inc = 1024 * whole + (delta * 1024 + 50) // 100
            for index, frame in enumerate(hits):
                row = 16 * index + (0 if tagged else 8)
                expected = row * 44100 * 15 * 1024 / inc
                assert 0 <= frame - expected < 32, (whole, fraction, index, frame, expected)
print("ok fast setup, fractional tempo, bounds, legacy lead-in, external clock and loop timing")
