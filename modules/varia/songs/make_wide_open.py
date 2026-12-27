#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Wide Open: the song of VARIA's demo film, written here as a standard MIDI file (wide-open.mid) for
tools/midi2hbk.py (songs/build.sh makes the .hbk).

Its hooks were written with ACE Music V1 Flash, an AI music generator, and taken as notes from the scores it writes:
the riff and the topline (RIFF, TOP) from one of its songs, the arpeggio (AR, ARP) and the acid line (ACID) from two
others. The arrangement, the bass, the drums and the sounds are this repository's; none of ACE's audio is used.

A minor, 125 BPM (a sixteenth 120 ms), 68 bars (2:10), Am F C G a bar a chord:
   1-8   intro      the pad opening, the topline's pickup on a glass bell, the arpeggio on a pluck
   9-16  groove     the riff on the pluck, a rubber bass, the kick
  17-24  acid       Driven Acid, the riff's rhythm coming back in chords, the build
  25-40  drop       the riff and its chords on SuperSAWs, the filter shut between the strokes (CC 74), the EDM kit
  41-48  breakdown  the topline on Vox Lead over one chord a bar; its repeated G is the second build
  49-64  drop 2     the riff with a voice under it, from bar 57 the topline over it
  65-68  outro

    modules/varia/songs/make_wide_open.py          -> songs/wide-open.mid"""
import struct
from pathlib import Path

HERE = Path(__file__).resolve().parent
TPB, ROW, BAR, BPM, NB = 480, 120, 1920, 125, 68
A, L, R, B, D = 0, 1, 2, 3, 9                   # the parts: chords, lead, arpeggio, bass; the drums
KICK, SNARE, CLAP, CHH, OHH, CRASH, RIDE, SHAKER, TOMS = 36, 38, 39, 42, 46, 49, 51, 70, (48, 45, 41)
P = dict(warm=11, anthem=18, pluck=20, bell=22, reese=35, sub=36, vox=41, acid=57, pan=61, cpluck=46)
ev = []
# the chords' voicings and the bass's notes: Am F C G, then the same higher
PR = [([60, 64, 69], 45, 0), ([60, 65, 69], 41, 0), ([60, 64, 67], 48, 0), ([59, 62, 67], 43, 0),
        ([64, 69, 72], 45, 0), ([65, 69, 72], 41, 0), ([64, 67, 72], 48, 0), ([62, 67, 71], 43, 0)]
RR = [(0, 3), (3, 3), (6, 3), (9, 3), (12, 2), (14, 2)]
RIFF = [[84, 84, 84, 84, 84, 83], [81, 81, 81, 81, 81, 79], [76, 76, 76, 76, 76, 79], [74, 74, 74, 74, 74, 83]]
TOP = [[(0, 8, 76), (10, 2, 76), (12, 2, 79), (14, 2, 79)], [(0, 6, 81), (6, 2, 79), (8, 6, 79), (14, 2, 76)], [(0, 8, 76)],
       [(6, 4, 84), (10, 2, 83), (12, 2, 81), (14, 2, 79)], [(0, 4, 81), (4, 4, 81)], [(6, 4, 84), (10, 2, 83), (12, 2, 81), (14, 2, 79)],
       [(0, 4, 79), (4, 4, 79), (8, 2, 79), (10, 2, 79), (12, 2, 79), (14, 2, 79)], [(0, 8, 79)]]
PICK = [(4, 2, 76), (6, 2, 79), (8, 2, 81), (10, 2, 83), (12, 2, 81), (14, 2, 79)]          # the topline's first bar, before the E
AR = [(0, 0), (2, 1), (4, 2), (6, 1), (7, 0), (9, 1), (11, 2), (13, 1), (14, 0)]
ARP = [(76, 69, 72), (77, 69, 72), (76, 67, 72), (74, 67, 71)]
ACID = [(0, 2, 57), (2, 2, 57), (4, 2, 64), (6, 2, 57), (8, 3, 65), (11, 3, 62), (14, 2, 64)]


def ch(b):                                      # (the higher voicings where the topline joins the riff: bars 33-40, 57-64)
    return PR[b % 4 + (4 if 32 <= b < 40 or 56 <= b < 64 or b < 16 and b % 8 > 3 else 0)]
def note(c, t, n, ln, v=100):
    ev.append((t, 2, bytes([0x90 | c, n, max(1, min(127, int(v)))]))); ev.append((t + ln, 1, bytes([0x80 | c, n, 0])))
def cc(c, b, row, k, v): ev.append((b * BAR + row * ROW, 0, bytes([0xB0 | c, k, max(0, min(127, int(v)))])))
def patch(c, b, name, row=-1): ev.append((max(0, b * BAR + row * ROW), 0, bytes([0xC0 | c, 8 + P[name]])))
def ramp(c, b, k, v0, v1, n=4):
    for i in range(n): cc(c, b, i * 16 // n, k, v0 + (v1 - v0) * i / n)


def under(n, root):                             # the chord note next below n (the hook's second voice)
    pcs = {x % 12 for x in root}
    m = n - 3
    while m % 12 not in pcs: m -= 1
    return m
def pad(b, v=84):
    for n in ch(b)[0]: note(A, b * BAR, n, BAR - ROW, v)
def line(c, b, ns, up=0, v=110, gap=20, stop=16):
    for r, ln, n in ns:
        if r < stop: note(c, b * BAR + r * ROW, n + up, min(ln, stop - r) * ROW - gap, v if r % 8 == 0 else v - 8)
def riff(c, b, up=0, v=118, low=False, gap=34, third=False):
    for (r, ln), n in zip(RR, RIFF[b % 4]):
        a = v if r in (0, 6, 12) else v - 8
        note(c, b * BAR + r * ROW, n + up, ln * ROW - gap, a)
        if low: note(c, b * BAR + r * ROW, n + up - 12, ln * ROW - gap, a - 6)
        if third: note(c, b * BAR + r * ROW, under(n, ch(b)[0]) + up, ln * ROW - gap, a - 12)
def chords(b, v=118, up=0, rows=RR, c=A):       # the chords struck with the riff
    for r, ln in rows:
        for n in ch(b)[0]: note(c, b * BAR + r * ROW, n + up, ln * ROW - 110, v if r in (0, 6, 12) else v - 12)
def arp(b, v=90, up=0):
    for r, k in AR: note(R, b * BAR + r * ROW, ARP[b % 4][k] + up, (1 if r in (6, 13) else 2) * ROW - 24, v if k == 0 else v - 14)
def acid(b, v=112, stop=16):                    # each note, then its octave a sixteenth on (slid into: the line stays legato)
    for r, ln, n in ACID:
        if r >= stop: continue
        note(A, b * BAR + r * ROW, n, ROW + 10 if n != 57 else ROW - 20, v + (10 if n != 57 else 0))
        if r + 1 < stop: note(A, b * BAR + (r + 1) * ROW, n - 12 if n != 57 else 45, (ln - 1) * ROW - 26, v - 22)
def bass(b, v=124, stop=16):                    # off the kick: the off-beat eighth, its sixteenth, the octave
    r0 = ch(b)[1]
    for i, o in ((2, 0), (3, 0), (6, 0), (7, 12), (10, 0), (11, 0), (14, 0), (15, 12)):
        if i < stop: note(B, b * BAR + i * ROW, r0 + o, ROW - 14, v if i % 4 == 2 else v - 14)
def rubber(b, v=108):
    r = ch(b)[1]
    for i, o, ln in ((0, 0, 2), (3, 0, 2), (6, 12, 1), (8, 0, 2), (11, 0, 2), (14, 7 if b % 8 != 7 else 12, 2)):
        note(B, b * BAR + i * ROW, r + o, ln * ROW - 20, v if i in (0, 8) else v - 12)
def drums(b, kick=True, clap=True, hats=2, crash=False, sn=None, ride=False, stop=16, fill=False, sv=(70, 110), rise=None):
    for i in range(stop):
        h = []
        if kick and i % 4 == 0: h.append((KICK, 124))
        if sn and i % sn == 0:                  # (a roll: louder to its end, the beats over the hits between them)
            h.append((SNARE, sv[0] + (sv[1] - sv[0]) * i / 16 - (0 if i % 4 == 0 else 8 if i % 2 == 0 else 20)))
        elif clap and i in (4, 12): h += [(SNARE, 122 if i == 4 else 127), (CLAP, 104 if i == 4 else 112)]
        if rise:                                # (the builds' lift: noise in sixteenths, louder and brighter all the way)
            h.append((SHAKER, rise[0] + (rise[1] - rise[0]) * i / 16 - (0 if i % 2 == 0 else 7)))
        if crash and i == 0: h.append((CRASH, 110))
        if ride and i % 4 == 2: h.append((RIDE, 112))
        elif hats and i % 4 == 2: h.append((OHH, 122 if hats > 1 else 100))
        elif hats > 1 and i % 4 != 2: h.append((CHH, 104 if i % 2 else 78))
        if fill and i >= 10 and i % 2 == 0 or fill and i in (13, 15): h = [x for x in h if x[0] == KICK] + [(TOMS[min(2, (i - 10) // 2)], 100)]
        for n, v in h[:3]: note(D, b * BAR + i * ROW, n, ROW // 2, v)


def gate(c, b, v, lo=0):                        # the drops: the filter open on every stroke of the riff, shut before the next
    for r, ln in RR:                            # (CC 74 acts on what sounds; a level, CC 7, only on the next note)
        cc(c, b, r, 74, v); cc(c, b, r + ln - 1, 74, lo)


LEV = {A: [(0, 118), (16, 127), (24, 104), (40, 112), (48, 98), (64, 118)], L: [(0, 116), (16, 100), (24, 127), (40, 118), (48, 127), (64, 112)],
       R: [(0, 104), (8, 122), (16, 108), (24, 80), (32, 108), (40, 92), (44, 92), (48, 84), (56, 127), (64, 96)], B: [(0, 127)]}


def at(b): return (b - 1, 14) if b in (24, 48) else (b, 0)      # (the drops' settings in the gap before them)


def song():
    for c, ls in LEV.items():
        for b, v in ls: cc(c, *at(b), 7, v)
    cc(L, *at(24), 74, 74); cc(L, 40, 0, 74, 70); cc(L, *at(48), 74, 78); cc(L, 64, 0, 74, 64)
    for b in range(NB):
        if b < 8:                               # ---- intro
            if b == 0: ramp(A, 0, 74, 34, 40)
            else: ramp(A, b, 74, 34 + 5 * b, 39 + 5 * b)
            pad(b, 88)
            if b in (0, 4): note(L, b * BAR, 88, 8 * ROW, 92)
            if b in (3, 7): line(L, b, PICK, 12, 94)
            if b in (1, 5): note(L, b * BAR + 8 * ROW, 84, 6 * ROW, 74)
            if b in (2, 6): note(L, b * BAR + 6 * ROW, 79, 6 * ROW, 74)
            if b >= 4:
                arp(b, 60 + (b - 4) * 9); ramp(R, b, 74, 32 + 9 * (b - 4), 41 + 9 * (b - 4), 2)
                drums(b, clap=False, hats=1 if b >= 6 else 0, fill=b == 7)
        elif b < 16:                            # ---- groove: the riff on the pluck, opening
            pad(b, 74); riff(R, b, -12 if b < 12 else 0, 112, low=b >= 12, gap=50); rubber(b, 122)
            ramp(R, b, 74, 42 + 4 * (b - 8), 46 + 4 * (b - 8), 2)
            drums(b, crash=b == 8, clap=True, hats=1 if b < 12 else 2, fill=b == 15)
            if b == 8: note(L, b * BAR, 88, 8 * ROW, 92)
            if b in (11, 13): line(L, b, TOP[3], 12, 88)
            if b in (12, 14): line(L, b, TOP[4] if b == 12 else TOP[6][:2], 12, 88)
        elif b < 24:                            # ---- acid and the build
            if b == 16:
                patch(A, b, "acid"); patch(B, b, "sub"); patch(R, b, "cpluck"); cc(A, b, 0, 74, 64); cc(R, b, 0, 74, 64)
            acid(b, stop=12 if b == 23 else 16)
            if b < 22:
                for r in (2, 6, 10, 14): note(B, b * BAR + r * ROW, 45, 2 * ROW - 24, 108)
            if b >= 17:                         # the riff's rhythm coming back, chords on it
                rows = [x for x in RR if b >= 20 or x[0] in (9, 12, 14)]
                chords(b, 80 if b < 20 else 80 + (b - 18) * 7, 12, [x for x in rows if b < 23 or x[0] < 12], R)
            if b < 20: drums(b, crash=b == 16, hats=2)
            elif b < 22: drums(b, clap=False, hats=1, sn=4 if b == 20 else 2, sv=((50, 60), (58, 70))[b - 20], rise=(30 + 25 * (b - 20), 55 + 25 * (b - 20)))
            else: drums(b, kick=b == 22, clap=False, hats=0, sn=1, stop=12 if b == 23 else 16, sv=((68, 86), (84, 114))[b - 22], rise=(30 + 25 * (b - 20), 55 + 25 * (b - 20)))
        elif b < 40:                            # ---- the drop: the riff
            if b == 24:
                patch(A, b, "anthem", -3); patch(L, b, "anthem", -3); patch(R, b, "pan", -3); cc(A, *at(b), 74, 72); cc(R, *at(b), 74, 64)
            chords(b); riff(L, b, v=124, low=True, gap=110); bass(b, stop=15 if b == 27 else 16); gate(A, b, 76); gate(L, b, 78)
            if b < 32: arp(b, 84)
            else: line(R, b, [n for n in TOP[(3, 4, 5, 6)[(b - 35) % 4]]] if b >= 35 else TOP[b - 32], 0, 104)
            drums(b, crash=b in (24, 28, 32, 36), hats=2, ride=b >= 38, fill=b in (31, 39))
        elif b < 48:                            # ---- the breakdown: the topline sung
            if b == 40: patch(A, b, "anthem"); patch(L, b, "vox"); patch(R, b, "bell"); patch(B, b, "reese"); ramp(A, 40, 74, 44, 47)
            else: ramp(A, b, 74, 44 + 3 * (b - 40), 47 + 3 * (b - 40))
            for h in (0, 8):                    # (struck twice a bar: WIDTH takes hold with a note)
                for n in ch(b % 4)[0]: note(A, b * BAR + h * ROW, n, 8 * ROW - 10, 100 if h == 0 else 86)
            if b < 47: line(L, b, TOP[b - 40], 0, 108)
            else:
                for r in range(12): note(L, b * BAR + r * ROW, 79, ROW - 20, 88 + 3 * r)      # (the G, in sixteenths, as sung)
            if b < 44:
                for r, k in ((2, 0), (6, 2), (12, 1)): note(R, b * BAR + r * ROW, ARP[b % 4][k] + 12, 3 * ROW, 74)
            else:
                r0 = ch(b)[1]; note(B, b * BAR, r0 - 12 if r0 > 45 else r0, (12 if b == 47 else 15) * ROW, 96)
                drums(b, kick=b < 46, clap=False, hats=0, sn=[8, 4, 2, 1][b - 44], stop=12 if b == 47 else 16,
                      sv=((46, 54), (52, 66), (64, 84), (80, 114))[b - 44], rise=(26 + 25 * (b - 44), 51 + 25 * (b - 44)))
        elif b < 64:                            # ---- the second drop: the riff with a voice under it, then the topline over it
            if b == 48:
                patch(A, b, "anthem", -3); patch(L, b, "anthem", -3); patch(R, b, "pan", -3); patch(B, b, "sub", -3); cc(A, *at(b), 74, 76); cc(R, *at(b), 74, 72)
            if b == 56: patch(R, b, "vox", -3); cc(R, b, 0, 74, 92)
            chords(b, 118); riff(L, b, v=124, low=True, third=b < 56, gap=110); bass(b, stop=15 if b == 51 else 16); gate(A, b, 80); gate(L, b, 82)
            if b < 56: arp(b, 88, 0)
            else: line(R, b, TOP[b - 56] if b < 63 else [(0, 4, 79), (4, 4, 79), (8, 4, 83), (12, 4, 86)], 0, 122)
            drums(b, crash=b % 4 == 0, hats=2, ride=b >= 56, fill=b in (55, 63))
        else:                                   # ---- the outro
            if b == 64: patch(A, b, "warm"); patch(L, b, "bell"); patch(R, b, "pluck"); cc(R, b, 0, 74, 58); cc(A, b, 0, 74, 60); note(D, b * BAR, CRASH, ROW, 104); note(D, b * BAR, KICK, ROW, 120)
            if b < 67:
                for n in ch(b % 4)[0]: note(A, b * BAR, n, BAR - ROW, 84)
                arp(b, 84 - (b - 64) * 14)
                line(L, b, [(0, 8, 76), (10, 2, 76), (12, 2, 79), (14, 2, 79)] if b == 64 else [(0, 6, 81), (6, 2, 79), (8, 8, 79)] if b == 65 else [(0, 12, 76)], 12, 92)
            else:
                for n in (57, 64, 71): note(A, b * BAR, n, 15 * ROW, 84)
                note(L, b * BAR, 93, 8 * ROW, 80)


def write(path):
    ev.sort(key=lambda e: (e[0], e[1]))
    nm = b"Wide Open"
    trk, last = bytearray(b"\0\xff\x03" + bytes([len(nm)]) + nm + b"\0\xff\x51\x03" + (60_000_000 // BPM).to_bytes(3, "big")), 0
    for t, _, m in ev:
        d = t - last; var = bytearray([d & 127]); d >>= 7
        while d: var.insert(0, 128 | d & 127); d >>= 7
        trk += var + m; last = t
    trk += b"\0\xff\x2f\0"
    Path(path).write_bytes(b"MThd" + struct.pack(">IHHH", 6, 0, 1, TPB) + b"MTrk" + struct.pack(">I", len(trk)) + trk)


if __name__ == "__main__":
    song()
    write(HERE / "wide-open.mid")
    print(f"{HERE / 'wide-open.mid'}: {len(ev) // 2} notes and changes")
