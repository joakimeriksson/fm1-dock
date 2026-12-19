#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Phase Shift: VARIA's song for its built-in effects (MFX, the public set's 57..64), written here note by note as a
standard MIDI file (phase-shift.mid) for tools/midi2hbk.py (songs/build.sh makes the .hbk). This repository's own,
composed for VARIA: nothing in it comes from any other song or tone.

A minor, 120 BPM, 52 bars (1:44), i - VI - III - VII two bars a chord. The tracks (VARIA's parts, channels 1..4, and the
drums on 10) and their patches, by program change (9 + n - 1: the set's patch n; the kit ELECTRO):
  1  Driven Acid (57)      a driven acid line, its cutoff moved by CC 74
  2  Phased Strings (58)   the chords; Gate Pad (62) in the break and the last part: a tremolo gate in sixteenths
  3  Ring Bell FX (64)     the intro's and the outro's bells; Pan Keys (61) the arpeggio, auto-panned; Crushed Lead
                           (63) the tune in the drop
  4  Ensemble Strings (59) a high pad in the drop; Chorus EP (60) off-beat chords after it

    modules/varia/songs/make_phase_shift.py          -> songs/phase-shift.mid"""
import struct
from pathlib import Path

HERE = Path(__file__).resolve().parent
TPB, ROW = 480, 120                             # ticks a beat, a sixteenth (a tracker row)
BAR = 16 * ROW
BPM = 120
P = {"Driven Acid": 57, "Phased Strings": 58, "Ensemble Strings": 59, "Chorus EP": 60, "Pan Keys": 61, "Gate Pad": 62,
     "Crushed Lead": 63, "Ring Bell FX": 64}
KIT_ELECTRO = 5
KICK, SNARE, CLAP, CHH, OHH, CRASH, SHAKER = 36, 38, 39, 42, 46, 49, 44

# the chords, two bars each: the pad's voicing, the acid's root, the arpeggio's notes
CHORDS = [("Am", [57, 60, 64], 45, [69, 72, 76]), ("F", [53, 57, 60], 41, [65, 69, 72]),
          ("C", [55, 60, 64], 48, [67, 72, 76]), ("G", [55, 59, 62], 43, [67, 71, 74])]


def chord(bar):
    return CHORDS[(bar // 2) % 4]


ev = []                                         # (tick, order, bytes): order puts program changes and CCs first


def note(ch, t, n, ln, vel=100):
    ev.append((t, 2, bytes([0x90 | ch, n, vel])))
    ev.append((t + ln, 1, bytes([0x80 | ch, n, 0])))


def pc(ch, t, prog):
    ev.append((t, 0, bytes([0xC0 | ch, prog])))


def cc(ch, t, num, v):
    ev.append((t, 0, bytes([0xB0 | ch, num, max(0, min(127, int(v)))])))


def patch(ch, t, name):
    """a part's patch from bar time t on: sent a row before (VARIA changes a part's patch once its last notes are out:
    a note in the same row would wait for it, and be lost)"""
    pc(ch, max(0, t - ROW), 9 + P[name] - 1)


def expr(ch, t, v):                             # CC 11, the part's expression (the gated pad's loudness)
    cc(ch, max(0, t - ROW), 11, v)


# ---- the parts, bar by bar (bar 0 is the first)
ACID = [0, None, 12, 0, 3, 0, 10, 12, None, 7, 0, 12, 3, None, 15, 12]          # offsets from the root, None: a rest
ACID_ACC = {0, 4, 7, 11, 14}


def acid(bar, cut):
    t0 = bar * BAR
    root = chord(bar)[2]
    for i, o in enumerate(ACID):
        if o is None:
            continue
        slide = i in (6, 14)                    # (overlapping the next: the mono patch glides)
        note(0, t0 + i * ROW, root + o, ROW * (2 if slide else 1) - (0 if slide else 20), 122 if i in ACID_ACC else 84)
    for k in range(4):
        cc(0, t0 + k * 4 * ROW, 74, cut[0] + (cut[1] - cut[0]) * k / 4)


def pad(bar, ch=1, vel=92):
    if bar % 2 == 0:                            # (a chord a two bars, held to the last row)
        for n in chord(bar)[1]:
            note(ch, bar * BAR, n, 2 * BAR - ROW, vel)


def high_pad(bar):
    if bar % 2 == 0:
        for n in chord(bar)[1]:
            note(3, bar * BAR, n + 12, 2 * BAR - ROW, 84)


def arp(bar):
    ns = chord(bar)[3]
    seq = [ns[0], ns[1], ns[2], ns[0] + 12, ns[2], ns[1], ns[0] + 12, ns[1] + 12]
    for i in range(16 if bar + 1 not in (20, 48) else 15):   # (the row before the part's next patch: a rest)
        note(2, bar * BAR + i * ROW, seq[i % 8], ROW - 10, 110 if i % 4 == 0 else 80)


def stabs(bar):
    for i in (2, 6, 10, 14):                    # off-beat chords
        for n in chord(bar)[1]:
            note(3, bar * BAR + i * ROW, n + 12, ROW, 100 if i == 2 else 85)


BELLS = [[(0, 76), (6, 72), (8, 69), (12, 72)], [(4, 74), (8, 76)]]


def bells(bar):
    root = chord(bar)[3][0] - 69                # (the bells follow the chord)
    for i, n in BELLS[bar % 2]:
        note(2, bar * BAR + i * ROW, n + root, 6 * ROW, 96)


# the drop's tune: eight bars (a row, a note, its length in rows)
TUNE = [[(0, 76, 3), (3, 74, 1), (4, 72, 2), (6, 69, 2), (8, 72, 2), (10, 74, 2), (12, 76, 2), (14, 79, 2)],
        [(0, 76, 8), (10, 74, 2), (12, 72, 4)],
        [(0, 81, 3), (3, 79, 1), (4, 77, 2), (6, 76, 2), (8, 72, 6), (14, 74, 2)],
        [(0, 72, 12), (12, 69, 4)],
        [(0, 76, 2), (2, 79, 2), (4, 84, 4), (8, 79, 2), (10, 76, 2), (12, 72, 4)],
        [(0, 76, 4), (4, 74, 4), (8, 72, 8)],
        [(0, 74, 3), (3, 71, 1), (4, 67, 2), (6, 71, 2), (8, 74, 4), (12, 76, 4)],
        [(0, 76, 14)]]


def tune(bar, k):
    for r, n, ln in TUNE[k % 8]:
        note(2, bar * BAR + r * ROW, n, ln * ROW - 15, 104)


def drums(bar, kick=True, clap=True, hats=2, crash=False, roll=0):
    t0 = bar * BAR
    for i in range(16):
        hits = []
        if kick and i % 4 == 0:
            hits.append((KICK, 120))
        if clap and i in (4, 12):
            hits.append((CLAP, 110))
        if hats == 1 and i % 4 == 2:
            hits.append((OHH, 86))
        if hats == 2:
            hits.append((OHH, 90) if i % 4 == 2 else (CHH, 74 if i % 2 else 58))
        if roll and i >= 16 - roll:
            hits.append((SNARE, 70 + 3 * (i - (16 - roll))))
        if crash and i == 0:
            hits.append((CRASH, 110))
        for n, v in hits[:3]:                   # (the tracker: three hits a row)
            note(9, t0 + i * ROW, n, ROW // 2, v)


def song():
    for b in range(52):
        t0 = b * BAR
        if b == 0:                              # bars 1..4: the strings and the bells
            patch(1, t0, "Phased Strings"), patch(2, t0, "Ring Bell FX"), patch(3, t0, "Ensemble Strings")
            expr(1, t0, 104)
        if b < 4:
            pad(b), bells(b)
        elif b < 12:                            # 5..12: the beat; the acid from 9, opening
            pad(b)
            bells(b) if b < 8 else None
            drums(b, clap=b >= 8, hats=1 if b < 8 else 2, crash=b in (4, 8))
            if b >= 8:
                acid(b, (24 + (b - 8) * 12, 36 + (b - 8) * 12))
        elif b < 20:                            # 13..20: the auto-panned arpeggio
            if b == 12:
                patch(2, t0, "Pan Keys")
            pad(b), arp(b), drums(b, crash=b == 12), acid(b, (72, 80) if b % 4 < 2 else (80, 64))
        elif b < 28:                            # 21..28: the break: the gated pad, the bells, a roll into the drop
            if b == 20:
                patch(1, t0, "Gate Pad"), patch(2, t0, "Ring Bell FX"), expr(1, t0, 127)
            pad(b, vel=100)
            if b < 24:
                bells(b), drums(b, kick=False, clap=False, hats=1)
            else:
                acid(b, (30 + (b - 24) * 14, 44 + (b - 24) * 14))
                drums(b, kick=b >= 26, clap=False, hats=2, roll=4 * (b - 23))
        elif b < 40:                            # 29..40: the drop: the crushed tune over strings and the ensemble pad
            if b == 28:
                patch(1, t0, "Phased Strings"), patch(2, t0, "Crushed Lead"), expr(1, t0, 104)
            pad(b), high_pad(b), tune(b, b - 28), drums(b, crash=b in (28, 36)), acid(b, (96, 88) if b % 2 else (88, 100))
        elif b < 48:                            # 41..48: the gate again, chorused off-beat chords, the arpeggio
            if b == 40:
                patch(1, t0, "Gate Pad"), patch(2, t0, "Pan Keys"), patch(3, t0, "Chorus EP"), expr(1, t0, 127)
            pad(b, vel=96), arp(b), stabs(b), drums(b, crash=b == 40, hats=2), acid(b, (84, 70))
        else:                                   # 49..52: the bells and the strings, the beat thinning out
            if b == 48:
                patch(1, t0, "Phased Strings"), patch(2, t0, "Ring Bell FX"), expr(1, t0, 104)
            if b < 51:
                bells(b)
            if b == 48:
                pad(b)
            if b == 50:
                for n in CHORDS[0][1]:
                    note(1, t0, n, 2 * BAR - ROW, 92)
            if b < 50:
                drums(b, clap=False, hats=1, crash=b == 48)


def write(path):
    ev.sort(key=lambda e: (e[0], e[1]))
    trk, last = bytearray(), 0
    trk += b"\x00\xff\x03" + bytes([len(b"Phase Shift (VARIA tracker)")]) + b"Phase Shift (VARIA tracker)"
    trk += b"\x00\xff\x51\x03" + (60_000_000 // BPM).to_bytes(3, "big")
    trk += b"\x00\xff\x58\x04\x04\x02\x18\x08"
    for t, _, msg in ev:
        d, var = t - last, bytearray([0])
        var = bytearray([d & 0x7F])
        d >>= 7
        while d:
            var.insert(0, 0x80 | (d & 0x7F))
            d >>= 7
        trk += var + msg
        last = t
    trk += b"\x00\xff\x2f\x00"
    path.write_bytes(b"MThd" + struct.pack(">IHHH", 6, 0, 1, TPB) + b"MTrk" + struct.pack(">I", len(trk)) + trk)


if __name__ == "__main__":
    song()
    write(HERE / "phase-shift.mid")
    print(f"{HERE / 'phase-shift.mid'}: {len(ev) // 2} notes and changes")
