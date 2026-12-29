#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""ACID, a song for GUNGA: writes songs/acid.hbk and gr_default_song.h. A, 124 BPM, straight.

Composed with ACE Music V1 Flash (one take's ABC score: its one bar of TB-303, and its form as heard: the line alone,
the beat from bar 9, breaks at 17 and 33), arranged for GUNGA. The ARP 2600's track is left for the player."""
from songlib import OFF, PC, acid, drums, first_song, fx, notes, scene, song, sweep, write_hbk

R0, S0 = acid("A1^ A1 - A1^ - . A1 - . . A1 - A#1^/ - G1/ -")       # the riff, with its rest
R1, S1 = acid("A1^ A1 - A1^ - . A1 - - . A1 - A#1^/ - G1/ -")       # and held
R2, S2 = acid("A1^ A1 - A2^/ - . A1 - A1 . A2^ - A#1/ - G1^/ -")    # with its octaves, for the peak
LINE = {0: (R0, S0), 1: (R1, S1), 2: (R2, S2)}
HUSH = notes({0: (OFF, 0)})
AM = (57, 60, 64)
STAB = notes({3: (AM, 90), 4: (OFF, 0), 6: (AM, 80), 7: (OFF, 0), 11: (AM, 86), 12: (OFF, 0)})

rim = drums(rim="...x..x....x..x.", ch="..x...x...x...x.")
beat = drums(kick="X...X...X...X...", clap="....x.......x...", oh="..x...x...x...x.", ch="xx.xxx.xxx.xxx.x")
hard = drums(kick="X...X...X...X..x", clap="....X.......X...", oh="..X...X...X...X.", ch="xx.xxx.xxx.xxx.x", rim="...x..x....x..x.")
crash = drums(kick="X...X...X...X...", cym="X...............", clap="....x.......x...", oh="..x...x...x...x.", ch="xx.xxx.xxx.xxx.x")
roll = drums(snare="x...x...x.x.xXXX", kick="............X.X.")
hit = drums(kick="X...............", cym="X...............")

# ACID1: a saw, high resonance, a deep envelope, hard accents; the stabs' sound; DUNKA: the 909
setup = [fx({0: [(70, 0), (71, 118)], 1: [(75, 100), (72, 50)], 2: [(76, 120), (74, 20)]}), 0,
         fx({0: [(PC, 5)], 2: [(91, 28), (95, 40)], 3: [(92, 85)]}), 0, fx({0: [(PC, 1)], 1: [(7, 120)]})]
P = scene([0] * 5, setup, n=4)
made = {}


def bar(line, lo, hi, drum=0, keys=0):
    k = (line, lo, hi, drum, keys)
    if k not in made:
        n, s = LINE[line]
        made[k] = scene([n, 0, keys, 0, drum], [sweep(s, lo, hi), 0, 0, 0, 0])
    return made[k]


intro = [bar(0, 16, 26), bar(0, 26, 34), bar(0, 34, 42), bar(0, 42, 50), bar(0, 36, 46, rim), bar(0, 46, 56, rim),
         bar(0, 56, 64, rim), bar(1, 64, 76, roll)]
a = [bar(1, 48, 56, crash), bar(1, 56, 64, beat), bar(1, 64, 72, beat), bar(1, 72, 60, beat)]
brk = [bar(1, 60, 70, hit), bar(1, 70, 80), bar(1, 80, 90), bar(1, 90, 100), bar(1, 100, 84), bar(1, 84, 70, rim),
       bar(1, 70, 90, rim), bar(1, 90, 112, roll)]
b = [bar(1, 60, 70, crash, STAB), bar(1, 70, 80, hard, STAB), bar(1, 80, 88, hard, STAB), bar(1, 88, 72, hard, STAB)]
brk2 = [bar(1, 100, 80, hit), bar(1, 80, 64), bar(1, 70, 90, rim), bar(1, 90, 112, roll)]
c = [bar(2, 72, 84, hard, STAB), bar(2, 84, 96, hard, STAB), bar(2, 96, 108, hard, STAB), bar(2, 108, 88, hard, STAB)]
out = [bar(1, 88, 64, hit), bar(1, 64, 40), bar(0, 40, 16)]
end = scene([HUSH, 0, HUSH, 0, 0], [0] * 5, n=8)
chain = [P, *intro, *a, *a, *brk, *b, *b, *brk2, *c, *c, *out, end]
S = song(124, [(x, 1, 0) for x in chain])
if __name__ == "__main__":
    first_song(S, "make_acid.py")
    write_hbk(S, "acid.hbk")
