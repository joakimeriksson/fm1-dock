#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""A FANTOM-06/07/08 scene's song as a standard MIDI file, for tools/midi2hbk.py (a VARIA song: 4 parts and drums).

  tools/fantom2mid.py DIR --list                    the scenes in DIR (FANTOM.SVD and SEQ/SEQ_SET/), their zones
  tools/fantom2mid.py DIR --scene 2 -o song.mid     scene 2's song (SEQ/SEQ_SET/A/002/SeqSet.SQS)
  tools/fantom2mid.py DIR --scene 2 -o song.mid --hbk song.hbk     ... and the VARIA song, through midi2hbk.py

DIR is a scene export as the FANTOM writes it to USB (a folder with FANTOM.SVD and SEQ/), or a SeqSet.SQS alone (no
names, tempo or zones then: --bpm, and the drum tracks by --drums).

What it does: the song plays the scene's pattern groups in its song order, a group for its bars, each track its own
pattern in the group (looping when the pattern is shorter); a track is its zone (track 1 zone 1). Zones that play the
same notes (layered tones) count once. Of the rest the drum zones (a drum kit) become the drum track, channel 10, and
the four melodic tracks with the most notes channels 1-4 (--tracks to choose them yourself). The tempo is the
scene's. --hbk then runs midi2hbk.py with a VARIA patch for each part, picked by its tone's name and its notes
(--pc to choose them), and the zones' levels.

The two files' layouts were worked out from FANTOM exports (no documentation of them is used): the SQS's header
(ticks a quarter, tracks), its song (group numbers), groups (a pattern a track, bars), patterns (records, bars) and
the 16-byte records (ticks since the one before, note, velocity, gate; 0x80 a record with only time); in the SVD the
scenes' records: the name, the tempo (1/100 BPM), per zone the tone's bank and number and the zone's level. Only notes,
the tempo and the levels are read: nothing of the tones."""
import argparse
import struct
import subprocess
import sys
from pathlib import Path

NONE = 0xFFFFFFFF
DRUM_MSB = 86                 # a zone's bank: a drum kit
USER_MSB = 87                 # a user tone (its name in the SVD's tones)


def u32(d, o):
    return struct.unpack(">I", d[o:o + 4])[0]


# ---- SeqSet.SQS ------------------------------------------------------------------------------------------------
def read_sqs(path):
    d = Path(path).read_bytes()
    if d[:4] != b"CSQS":
        raise SystemExit(f"{path}: not a FANTOM sequence (CSQS)")
    tpq, ntrk = u32(d, 0x10), u32(d, 0x14)
    pats, p = {}, 0x2620
    for i in range(ntrk * 8):                          # 8 patterns a track, 48 bytes each
        o = 0xE10 + i * 0x30
        count, bars = u32(d, o), u32(d, o + 12)
        if not count:
            continue
        t, notes = 0, []
        for k in range(count - 2):                     # the block's last two records end it
            r = d[p + 16 * k:p + 16 * k + 16]
            t += struct.unpack(">H", r[:2])[0]
            if r[2] < 0x80:
                notes.append((t, r[2], max(1, r[6]), u32(r, 12)))
        p += 16 * count
        pats[(i // 8, i % 8)] = dict(bars=bars, notes=notes)
    groups = []
    for g in range(16):                                # 16 a pattern a track, then the bars
        o = 0x514 + g * 0x70
        groups.append(dict(pattern=[None if (v := u32(d, o + 4 * k)) == NONE else v for k in range(16)],
                           bars=u32(d, o + 0x40)))
    steps = []
    for s in range(32):
        v = u32(d, 0x110 + s * 0x20)
        if v == NONE or v >= len(groups):
            break
        steps.append(v)
    return dict(tpq=tpq, tracks=ntrk, patterns=pats, groups=groups, steps=steps or [0])


def flatten(seq):
    """{track: [(tick, note, velocity, gate)]} and the song's length in ticks"""
    bar = seq["tpq"] * 4
    out, t0 = {}, 0
    for g in seq["steps"]:
        grp = seq["groups"][g]
        span = grp["bars"] * bar
        for trk, pi in enumerate(grp["pattern"][:seq["tracks"]]):
            pt = seq["patterns"].get((trk, pi)) if pi is not None else None
            if not pt or not pt["bars"]:
                continue
            plen = pt["bars"] * bar
            for rep in range(0, span, plen):
                for t, n, v, gate in pt["notes"]:
                    if t < plen and rep + t < span:
                        out.setdefault(trk, []).append((t0 + rep + t, n, v, max(1, min(gate, span - rep - t))))
        t0 += span
    for v in out.values():
        v.sort()
    return out, t0


# ---- FANTOM.SVD ------------------------------------------------------------------------------------------------
def svd_chunks(d):
    if d[2:6] != b"SVD5":
        raise SystemExit("not a FANTOM .SVD")
    out, o = {}, 0x10
    while d[o + 4:o + 8] == b"KY19":
        cid, (off, ln) = d[o:o + 3].decode(), struct.unpack("<II", d[o + 8:o + 16])
        n, size, head, _ = struct.unpack("<4I", d[off:off + 16])
        out[cid] = [d[off + head + i * size:off + head + (i + 1) * size] for i in range(n)]
        o += 16
    return out


def read_scenes(path):
    c = svd_chunks(Path(path).read_bytes())
    tones = [r[:16].decode("ascii", "replace").strip() for r in c.get("PAT", [])]
    scenes = []
    for r in c.get("PRF", []):
        zones = []
        for z in range(16):                            # from 0x194, 0x48 a zone
            o = 0x194 + z * 0x48
            msb, lsb, pc, level = r[o], r[o + 1], r[o + 2], r[o + 7]
            name = tones[pc] if msb == USER_MSB and lsb == 0 and pc < len(tones) else f"preset {msb}/{lsb}/{pc + 1}"
            zones.append(dict(msb=msb, lsb=lsb, pc=pc, level=level, drums=msb == DRUM_MSB, tone=name))
        scenes.append(dict(name=r[:16].decode("ascii", "replace").strip(),
                           bpm=struct.unpack("<H", r[0x38:0x3A])[0] / 100, zones=zones))
    return scenes


# ---- VARIA's patches for the parts -----------------------------------------------------------------------------
# (a word in the tone's name, the public set's patch): the first that matches
WORDS = [("acid", 33), ("303", 33), ("sub", 2), ("reese", 35), ("bass", 1), ("bs", 1), ("string", 12), ("str", 12),
         ("choir", 48), ("vox", 41), ("pad", 11), ("brass", 16), ("stab", 37), ("hit", 37), ("arp", 56), ("seq", 56),
         ("bell", 22), ("pluck", 20), ("mallet", 21), ("ep", 39), ("piano", 19), ("key", 19), ("organ", 39),
         ("lead", 7), ("saw", 18), ("sync", 9), ("fm", 23), ("sweep", 14), ("noise", 42)]


LOOPS = ("drum", "rythm", "rhythm", "bpm", "loop", "phrase")   # a tone that is a recorded rhythm: not a part


def is_loop(tone):
    return any(w in tone.lower() for w in LOOPS)


def pick_patch(tone, notes, tpq):
    low = tone.lower()
    for w, n in WORDS:
        if w in low.replace("-", " ").split() or (len(w) >= 3 and w in low):
            return n
    if not notes:
        return 11
    pitch = sum(n for _, n, _, _ in notes) / len(notes)
    gate = sorted(g for *_, g in notes)[len(notes) // 2] / tpq
    if pitch < 52:
        return 1                                       # low: Saw Bass
    if gate >= 3:
        return 11                                      # long: Warm Pad
    if gate <= 0.4:
        return 20                                      # short: Poly Pluck
    return 7                                           # Mono Saw Lead


# ---- the MIDI file ---------------------------------------------------------------------------------------------
def vlq(n):
    b = [n & 0x7F]
    while n > 127:
        n >>= 7
        b.insert(0, 0x80 | n & 0x7F)
    return bytes(b)


def write_midi(path, tpq, bpm, chans):
    """chans: {channel 0..15: [(tick, note, velocity, gate)]}"""
    def chunk(ev):
        out, t = bytearray(), 0
        for tick, data in sorted(ev, key=lambda e: (e[0], e[1][0] & 0xF0 == 0x90)):   # offs before ons
            out += vlq(tick - t) + data
            t = tick
        return b"MTrk" + struct.pack(">I", len(out) + 4) + out + b"\x00\xff\x2f\x00"
    us = round(60e6 / bpm)
    trk = [chunk([(0, b"\xff\x51\x03" + us.to_bytes(3, "big"))])]
    for ch, notes in sorted(chans.items()):
        ev = []
        for t, n, v, g in notes:
            ev.append((t, bytes([0x90 | ch, n, min(127, v)])))
            ev.append((t + g, bytes([0x80 | ch, n, 0])))
        trk.append(chunk(ev))
    Path(path).write_bytes(b"MThd" + struct.pack(">IHHH", 6, 1, len(trk), tpq) + b"".join(trk))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("dir", help="a FANTOM scene export (FANTOM.SVD, SEQ/), or a SeqSet.SQS")
    ap.add_argument("--list", action="store_true", help="the scenes, their zones and their songs")
    ap.add_argument("--scene", type=int, default=1, help="the scene (1..): SEQ/SEQ_SET/A/<nnn>/SeqSet.SQS")
    ap.add_argument("-o", help="the MIDI file")
    ap.add_argument("--tracks", help="the melodic tracks (zones 1..16) for parts 1-4, e.g. 1,3,4,5")
    ap.add_argument("--drums", help="the drum tracks (zones 1..16), merged into channel 10 (default: the drum kits')")
    ap.add_argument("--bpm", type=float, help="the tempo (default: the scene's)")
    ap.add_argument("--transpose", type=int, default=0, help="semitones, the melodic parts")
    ap.add_argument("--hbk", help="also the VARIA song (.hbk), through midi2hbk.py")
    ap.add_argument("--pc", help="the parts' patches for --hbk: the public set's numbers (1..64), then the kit (1..)")
    ap.add_argument("--kit", type=int, default=1, help="the drum kit for --hbk (VARIA's 1..)")
    a = ap.parse_args()

    src = Path(a.dir)
    if src.is_file():
        sqs_of, scenes = (lambda n: src), []
    else:
        svd = src / "FANTOM.SVD"
        scenes = read_scenes(svd) if svd.exists() else []
        sqs_of = lambda n: src / "SEQ" / "SEQ_SET" / "A" / f"{n:03d}" / "SeqSet.SQS"   # noqa: E731

    if a.list:
        n = 1
        while sqs_of(n).exists() or n <= len(scenes):
            sc = scenes[n - 1] if n <= len(scenes) else None
            p = sqs_of(n)
            head = f"scene {n}: {sc['name'] if sc else '?'}" + (f", {sc['bpm']:g} BPM" if sc else "")
            if not p.exists():
                print(head + ", no song")
                n += 1
                continue
            seq = read_sqs(p)
            notes, length = flatten(seq)
            print(head + f", song {length / seq['tpq'] / 4:g} bars")
            for trk in sorted(notes):
                z = sc["zones"][trk] if sc else None
                print(f"  zone {trk + 1:2d}: {len(notes[trk]):4d} notes  " +
                      (f"{'DRUMS ' if z['drums'] else ''}{z['tone']}, level {z['level']}" if z else ""))
            n += 1
            if src.is_file():
                break
        return

    sc = scenes[a.scene - 1] if a.scene <= len(scenes) else None
    seq = read_sqs(sqs_of(a.scene))
    notes, length = flatten(seq)
    bpm = a.bpm or (sc["bpm"] if sc else 120.0)
    zone = lambda t: sc["zones"][t] if sc else dict(drums=False, tone="", level=100)      # noqa: E731
    if a.drums is not None:
        dtr = [int(x) - 1 for x in a.drums.split(",") if x]
    else:
        dtr = [t for t in notes if zone(t)["drums"] and zone(t)["level"]]
    mel = [t for t in sorted(notes) if t not in dtr and zone(t)["level"]]
    if a.tracks:
        mel = [int(x) - 1 for x in a.tracks.split(",")]
    else:
        loops = [t for t in mel if is_loop(zone(t)["tone"])]
        for t in loops:
            print(f"  zone {t + 1} ({zone(t)['tone']}) left out: its tone plays a recorded rhythm (--tracks to keep it)")
        mel = [t for t in mel if t not in loops]
        seen, keep = {}, []
        for t in sorted(mel, key=lambda t: -zone(t)["level"]):    # layered zones: the loudest one
            key = tuple((x, n) for x, n, _, _ in notes[t])
            if key not in seen:
                seen[key] = t
                keep.append(t)
        mel = sorted(sorted(keep, key=lambda t: -len(notes[t]))[:4])
    chans = {}
    for i, t in enumerate(mel):
        chans[i] = [(x, max(0, min(127, n + a.transpose)), v, g) for x, n, v, g in notes.get(t, [])]
    drum = sorted(e for t in dtr for e in notes.get(t, []))
    if drum:
        chans[9] = drum
    if not a.o:
        raise SystemExit("-o: the MIDI file")
    write_midi(a.o, seq["tpq"], bpm, chans)
    pcs = [int(x) for x in a.pc.split(",")] if a.pc else [pick_patch(zone(t)["tone"], notes.get(t, []), seq["tpq"])
                                                          for t in mel]
    print(f"{a.o}: {sc['name'] if sc else sqs_of(a.scene)}, {bpm:g} BPM, {length / seq['tpq'] / 4:g} bars")
    for i, t in enumerate(mel):
        print(f"  part {i + 1}: zone {t + 1} ({zone(t)['tone'] or '-'}), {len(chans[i])} notes -> patch {pcs[i]}")
    if drum:
        print(f"  drums:  zone(s) {', '.join(str(t + 1) for t in dtr)}, {len(drum)} notes")
    if a.hbk:
        kit = pcs[len(mel)] if len(pcs) > len(mel) else a.kit
        lv = [min(127, round(zone(t)["level"] * 127 / 100)) for t in mel]
        cmd = [sys.executable, str(Path(__file__).with_name("midi2hbk.py")), a.o, "-o", a.hbk, "--module", "VARIA",
               "--layout", "varia", "--channels", ",".join(str(i + 1) for i in range(len(mel))) + ",10",
               "--pc", ",".join(str(8 + p) for p in pcs[:len(mel)]) + f",{kit}",
               "--level", ",".join(str(x) for x in lv) + ",-1"]
        print(" ".join(cmd[1:]))
        subprocess.run(cmd, check=True)


if __name__ == "__main__":
    main()
