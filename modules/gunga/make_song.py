#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""GUNGA's song before DUNKA DUNKA: writes songs/first.hbk. A minor, 126 BPM."""
from songlib import OFF, PC, acid, drums, fx, notes, scene, song, sweep, write_hbk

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

write_hbk(song(126, chain), "first.hbk")
