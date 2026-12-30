#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""ACID FUNK, a complete song for GUNGA: writes songs/acidfunk.hbk. A minor, 120 BPM, straight.

Composed with ACE Music V1 Flash (one take's ABC score: its two bars of TB-303, and its chords, top line E D C B and
drums as heard), arranged for GUNGA: verse, bridge (F G Am E, written here), break, last verse and an end."""
from songlib import OFF, PC, SLD, acid, drums, fx, notes, scene, song, write_hbk

BASS = {
    "1": acid("A1^ A1 A2^ - G#2 - G2/ . F2^ - . F2^ - . E2^/ -"),     # the two bars
    "2": acid("- E2^ - . E2 - F2^/ . F2 - . F2^ - . E2^/ -"),
    "p": acid("A1 A1 A2/ - G#2 - G2/ - F2 - . F2 - . E2/ -"),         # with no accents: the break
    "q": acid("- E2 - . E2 - F2/ - F2 - . F2 - . E2/ -"),
    "F": acid("F1^ F1 F2^ - . F1 - F2 F1^ - . F1 F2^/ - F#1 ."),     # the bridge
    "G": acid("G1^ G1 G2^ - . G1 - G2 G1^ - . G1 G2^/ - G#1 ."),
    "A": acid("A1^ A1 A2^ - . A1 - A2 A1^ - . A1 A2^/ - G1 ."),
    "E": acid("E1^ E1 E2^ - . E1 - E2 E1^ - E1 G#1^ . B1 E2^/ -"),
    "s": acid("- E2 - . E2 - F2/ - F2 - . F2 - . . ."),               # its last bar: a stop before the drop
    ".": (notes({0: (OFF, 0)}), []),
    "z": acid("A1^ - - - A2/ - - - A1/ - - - - - - -"),
}
AM, G, F, E = (57, 60, 64), (55, 59, 62), (53, 57, 60), (52, 56, 59)      # their roots low, their tops E D C B


def stabs(*hits, v=90):                          # (row, chord, or the bass's own note an octave up): two rows long
    o = {r: (c, v if isinstance(c, tuple) else 84) for r, c in hits}
    for r, _ in hits:
        if r < 14 and r + 1 not in o:
            o.setdefault(r + 2, (OFF, 0))
    return notes(o)


def comp(c):                                     # the bridge: one chord a bar, its root with the bass between
    return stabs((0, c[0]), (2, c), (6, c), (8, c[0]), (10, c), (13, c))


KEYS = {"1": stabs((0, 57), (2, AM), (4, 56), (6, G), (8, 53), (11, F), (14, E)),
        "2": stabs((1, 52), (4, E), (6, F), (8, 53), (11, F), (14, E)),
        "F": comp(F), "G": comp(G), "A": comp(AM), "E": comp(E),
        "p": notes({0: (AM, 76), 6: (G, 74), 8: (F, 76), 14: (E, 74)}), "q": notes({6: (F, 76), 14: (E, 74)}),
        "z": notes({0: (AM, 96), 15: (OFF, 0)}), ".": notes({0: (OFF, 0)})}


def tune(**r):                                   # r0=76: a note on the row
    return notes({int(k[1:]): (n, 92 if int(k[1:]) % 4 == 0 else 84) for k, n in r.items()})


HOOK = {"1": tune(r0=76, r2=76, r6=74, r8=72, r11=72, r14=71), "2": tune(r3=71, r6=72, r8=72, r11=69, r14=68)}
ANSW = {"1": tune(r0=76, r2=81, r6=79, r8=77, r11=77, r14=76), "2": tune(r3=76, r6=77, r11=72, r12=74, r14=71)}
OVER = {"F": tune(r0=77, r3=76, r6=72, r10=69), "G": tune(r0=74, r3=79, r6=74, r10=71),
        "A": tune(r0=76, r3=72, r6=76, r10=81), "E": tune(r0=80, r3=76, r6=71, r10=76, r12=74, r14=71)}

K = "X...X...X...X..."
D = dict(
    kick=drums(kick=K, ch="..x...x...x...x."),
    beat=drums(kick=K, clap="....X.......X...", snare="....x.......x...", oh=".......x.......x", ch="x.o.x.o.x.o.x.o."),
    full=drums(kick="X...X...X...X..x", clap="....X.......X...", snare="....x.......x...", oh=".......x.......x", ch="xoxoxoxoxoxoxoxo", rim=".o.........o...."),
    cow=drums(kick="X...X...X...X..x", clap="....X.......X...", snare="....x.......x...", oh="..x...x...x...x.", ch="xo.oxo.oxo.oxo.o", cow=".x.....x...x...x"),
    crash=drums(kick=K, cym="X...............", clap="....X.......X...", snare="....x.......x...", oh=".......x.......x", ch="..x.x.x.x.x.x.x."),
    fill=drums(kick="X...X...X.....X.", clap="....X...........", snare=".......x..x.xXXX", oh="..x...x........."),
    toms=drums(kick="X...X...X.......", clap="....X...........", ht="........x.x.....", mt="...........xx...", lt=".............xXX"),
    hats=drums(ch="..x...o...x...o.", rim=".o.........o...."),
    roll=drums(snare="o...o...o.o.oxX.", ch="..o...o...o.....", kick="X..............."),
    hit=drums(kick="X...............", cym="X..............."),
    none=0)

OPEN = 12                                        # how much more open the 303's filter is than the sweeps say
# ACID1: a saw, its filter, a hard accent, a short decay, its output driven (CC 77); the pluck and the piano, opened;
# DUNKA: the HYBRID kit, an 808's kick under a 909's snare, clap and hats
setup = [fx({0: [(70, 0), (71, 116)], 1: [(75, 110), (72, 30)], 2: [(76, 127), (74, 36)], 3: [(77, 64), (7, 127)]}),
         fx({0: [(PC, 2)], 1: [(74, 66)], 2: [(91, 30), (7, 60)]}),
         fx({0: [(PC, 5)], 1: [(74, 100)], 2: [(91, 18), (95, 32)], 3: [(92, 85), (7, 112)]}), 0,
         fx({0: [(PC, 2)], 1: [(7, 102)]})]
P = scene([0] * 5, setup, n=4)
made = {}


VOL = [100, 90]                                  # the part of the song being written: the 303's level and the drums'


def turn(slides, a, b, vol):                     # the filter over the bar, the line's slides, its level on the first row
    return fx({r: [(74, a + (b - a) * r // 15)] + ([(SLD, 0)] if r in slides else [(7, vol)] if r == 0 else []) for r in range(16)})


def bar(b, lo, hi, dr="none", lead=0, keys=None):
    k = (b, lo, hi, dr, lead, keys, *VOL)
    if k not in made:
        n, s = BASS[b]
        made[k] = scene([n, lead, KEYS[keys] if keys else 0, 0, D[dr]],
                        [turn(s, min(127, lo + OPEN), min(127, hi + OPEN), VOL[0]), 0, 0, 0, fx({0: [(7, VOL[1])]})])
    return made[k]


def at(bass, drum):
    VOL[:] = [bass, drum]


def verse(a, b, tn, d=("full",) * 4, line="12"):  # four bars, the filter from a up to b and half back
    x = [a + (b - a) * i // 3 for i in range(4)] + [(a + b) // 2]
    return [bar(line[i % 2], x[i], x[i + 1], d[i], tn[line[i % 2]] if tn else 0, line[i % 2]) for i in range(4)]


def bridge(a, b, tn, last):
    x = [a, a + (b - a) // 3, a + 2 * (b - a) // 3, b, a]
    return [bar(c, x[i], x[i + 1], (("cow",) * 3 + (last,))[i], tn[c] if tn else 0, c) for i, c in enumerate("FGAE")]


at(96, 80)
intro = [bar("1", 14, 24), bar("2", 24, 34), bar("1", 34, 42, "hats"), bar("2", 42, 52, "roll")]
at(104, 84)
groove = [bar("1", 36, 42, "kick"), bar("2", 42, 48, "kick"), bar("1", 48, 54, "kick"), bar("2", 54, 62, "fill")]
at(108, 86)
v1 = verse(46, 62, None, ("crash", "beat", "beat", "beat")) + verse(46, 66, None, ("beat", "beat", "beat", "fill"))
at(118, 98)
v2 = verse(50, 72, HOOK, ("crash", "full", "full", "full")) + verse(50, 76, ANSW, ("full", "full", "full", "toms"))
at(106, 88)
b1 = bridge(54, 74, None, "cow")
at(116, 96)
b1b = bridge(58, 82, OVER, "fill")
at(84, 78)
brk = [bar("p", 60, 66, "hit", 0, "p"), bar("q", 66, 72, "none", 0, "q"), bar("p", 72, 80, "none", 0, "p"), bar("q", 80, 88, "none", 0, "q"),
       bar("p", 70, 80, "hats", HOOK["1"], "p"), bar("q", 80, 92, "hats", HOOK["2"], "q")]
at(100, 90)
brk += [bar("p", 84, 98, "hats", ANSW["1"], "p"), bar("s", 98, 114, "roll", 0, "q")]
at(127, 112)
v3 = verse(60, 88, HOOK, ("crash", "cow", "cow", "cow")) + verse(60, 88, ANSW, ("cow", "cow", "cow", "toms"))
at(104, 86)
out = [bar("1", 70, 56, "beat", 0, "1"), bar("2", 56, 46, "beat", 0, "2"), bar("1", 46, 36, "kick"), bar("2", 36, 80, "fill")]
at(127, 112)
last = bar("z", 90, 20, "hit", tune(r0=81), "z")
end = scene([BASS["."][0], 0, KEYS["."], 0, 0], [0] * 5, n=8)
chain = [P, *intro, *groove, *v1, *v2, *b1, *b1b, *brk, *v3, *b1b, *v3, *out, last, end]
S = song(120, [(x, 1, 0) for x in chain])
if __name__ == "__main__":
    write_hbk(S, "acidfunk.hbk")
    print(len(chain) - 2, "bars")
