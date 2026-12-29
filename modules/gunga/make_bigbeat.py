#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""BREAKER, a big beat song for GUNGA: writes songs/bigbeat.hbk. E minor, 127 BPM, straight.

Two things, as in the ACE Music V1 Flash take it follows bar by bar (its score, and its spectrogram): one TB-303 riff,
low, held and driven until it is a wall, and one broken beat (kick on 1 and 11, snare on 5, 8, 10, 13 and 16). What
moves is what is there: the riff alone, the beat, the low end taken out, the filter opened, a fill, everything again."""
import json
import os

from songlib import OFF, PC, acid, drums, fx, notes, scene, song, write_hbk

LINES = dict(                                    # the riff, as heard: no gap in it, no accent
    a="E1 - - - E2 - E1 D2 - E1 - - - - - -", b="E1 - - - E2 - E1 D2 - E1 - - G2 - - -",
    c="E1 - - - E2 - E1 D2 - E1 - - - - E1 -", d="E1 - E1 - E2 - E1 D2 - E1 - - G2 - - -",
    f=". . . . . . . . . . . . G2 - - -",       # (a fill's bar)
    z="E1 - - - - - - - - - - - - - - -")


def line(k, up=0):                               # a line, so many octaves up; its rest at the start lets the last note go
    s = LINES[k]
    for n in "21":
        s = s.replace(n, str(int(n) + up))
    return acid(s)[0] if s[0] != "." else notes({0: (OFF, 0), 12: (43 + 12 * up, 0)})


D = dict(
    beat=drums(kick="x.........x.....", snare="....X..x.x..X..x", clap="....X..x.x..X..x", ch="x.x.x.x.x.x.x.x.", oh="..x...x.......x."),
    crash=drums(kick="x.........x.....", snare="....X..x.x..X..x", clap="....X..x.x..X..x", ch="..x.x.x.x.x.x.x.", cym="x..............."),
    thin=drums(snare="....X..x.x..X..x", ch="x.x.x.x.x.x.x.x."),
    fill=drums(kick="X.X.......X.....", snare="....X..X.X..X..x", clap="....X..X.X..X..x", oh="x...x...x...x..."),
    hit=drums(kick="X...............", cym="X..............."), none=0)

T = dict(cut=110, reso=110, env=0, dec=100, ext=64, drv=70, lvl=100, dd=100, kt=30, kd=40, st=70, sm=127, dl=100, acut=127, ares=50, adrv=60, alvl=90)
T.update(json.loads(os.environ.get("BB", "{}")))   # (for trying sounds)
CUT = T["cut"]
# ACID1: a saw, high resonance, the filter open; ARP 2600: WARM BASS two octaves up, driven: the wall over the 303;
# DUNKA: the 909 kit (its kick falls from 200 Hz to 45), all of it driven
setup = [fx({0: [(70, 0), (71, T["reso"])], 1: [(75, T["dec"]), (72, T["env"])], 2: [(76, 0), (74, CUT)],
             3: [(77, T["ext"]), (12, T["drv"])]}),
         fx({0: [(PC, 0)], 1: [(74, T["acut"]), (71, T["ares"])], 2: [(12, T["adrv"]), (7, T["alvl"])]}), 0, 0,
         fx({0: [(PC, 1)], 1: [(12, T["dd"])], 2: [(16, 0), (20, T["kt"])], 3: [(21, T["kd"])],
             4: [(16, 1), (24, T["sm"])], 5: [(20, T["st"]), (22, 110)], 6: [(16, 2), (23, 78)], 7: [(21, 90)]})]
P = scene([0] * 5, setup, n=8)
made = {}


def bar(b, dr="none", lo=CUT, hi=None, low=1, wall=None, vol=None, dl=None):
    """a bar: the riff, the beat, the 303's filter from lo to hi, low 0: the low end out (the 303 an octave up, further
    back); the wall's cutoff; the 303's level and the drums'"""
    k = (b, dr, lo, hi, low, wall, vol, dl)
    if k not in made:
        h, v = lo if hi is None else hi, (T["lvl"] - (0 if low else 48)) if vol is None else vol
        f = fx({r: [(74, max(0, min(127, lo + (h - lo) * r // 15)))] + ([(7, v)] if r == 0 else []) for r in range(16)})
        made[k] = scene([line(b, 0 if low else 1), line(b, 2 if low else 3), 0, 0, D[dr]],
                        [f, fx({0: [(74, T["acut"] if wall is None else wall), (7, T["alvl"] - (0 if low else 22))]}), 0, 0,
                         fx({0: [(7, T["dl"] if dl is None else dl)]})])
    return made[k]


def bars(line, dr="none", **k):
    return [bar(c, dr, **k) for c in line]


def rise(line, dr, a, b, **k):                   # the filter from a to b over the whole of it
    n = len(line)
    return [bar(c, dr, a + (b - a) * i // n, a + (b - a) * (i + 1) // n, **k) for i, c in enumerate(line)]


HI = dict(low=0)
FULL = [bar("a", "crash")] + bars("bab", "beat")
intro = bars("abab") + bars("ab") + bars("a", **HI) + [bar("f", "fill")]
main = FULL + bars("abab", "beat") + bars("abab", "beat")
brk = bars("aba", **HI) + [bar("f", "fill")]
solo = bars("cdcd")
lift = rise("cdcd", "thin", 40, 80, wall=70, dl=60, **HI) + rise("cdc", "thin", 80, 127, wall=100, dl=70, **HI) + [bar("f", "fill")]
last = FULL + rise("cdcd", "beat", 60, 127)
REST = notes({0: (OFF, 0)})
end = scene([REST, REST, 0, 0, 0], [0] * 5, n=8)
chain = [P, *intro, *main, *brk, *FULL, *solo, *lift, *FULL, *brk, *last, bar("z", "hit", 127, 30), end]
if os.environ.get("BB_TEST"):
    chain = [P, *bars("ab"), *bars("ab", "beat"), *bars("ab", **HI), end]
S = song(127, [(x, 1, 0) for x in chain])
if __name__ == "__main__":
    write_hbk(S, "bigbeat.hbk")
    print(len(chain) - 2, "bars")
