#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""A standard MIDI file as a tracker song (modules/lib/tracker.c, docs/TRACKER.md) in a .hbk, for `tools/dock.py
bank-put` or the fm1-dock page's Presets box.

  tools/midi2hbk.py SONG.mid -o SONG.hbk --module VARIA --layout varia [--pc 26,9,12,37] [--level 127,120,127,127]
  tools/midi2hbk.py SONG.mid -o SONG.hbk --module BAND --layout pack --channels 1,2,10,11

What it does: the channels (--channels, in track order) become the tracks; the notes are put on the 16th-note grid
(a row; a pattern a 4/4 bar of 16 rows); a track plays one chord at a time (up to the layout's notes; a note that
starts while another of its track sounds ends that one), its notes end at an OFF where nothing follows them; a drum
track (--drums) has no OFFs. CC 11 and CC 74 (--cc) go into the cells' FX slots, each bar starting with the values
in force, so equal bars are one pattern (the song's order lists them); notes struck again faster than the grid (a
roll, a ratchet: the same notes at an even spacing of MIDI clocks, 6 a row, from a row on) are one note with a repeat
(RPT, the spacing) and a stop where the next would fall past their last; the file's program changes go in where they
stand (a part's patch changed in the song), before the CCs. A one-row pattern first sets the tracks up:
--pc a program change each (a module's own numbers: VARIA's 0..8 are its OWN 1..9, 9 the set's patch 1), --level
CC 7 each, --set any other CCs (TRACK:CC=VALUE, tracks from 1: VARIA's mix, `2:10=40,2:91=60,5:91=30`); the pattern
has as many rows as its FX need (two a row on VARIA; the tracker gives them no time by MIDI clock or going round). The tempo is the file's first. Where the song does not fit (more
distinct bars than patterns), it stops."""
import argparse
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hbdeploy as hd  # noqa: E402

LAYOUTS = {   # tracks, patterns, rows, order, notes, FX slots, words, magic, the first bank, and the module's banks
    "pack": dict(tracks=4, pats=16, rows=16, order=128, notes=3, fx=1, words=24, magic=0x32534B50, idx=0, max_banks=1,
                 packed=False),
    "varia": dict(tracks=5, pats=64, rows=16, order=128, notes=3, fx=2, words=0, magic=0x31545256, idx=10, max_banks=2,
                  packed=True),  # (VARIA keeps it packed: "VRZ1", its length, the zeros as runs: varia_module.c tk_save)
}
OFF, PC, RPT, SWG, WLEN = 0xFF, 128, 129, 130, 48
BANK = 8176                                     # a bank's bytes (hb_module.h HB_BANK_MAX)


def read_midi(path):
    d = Path(path).read_bytes()
    if d[:4] != b"MThd":
        raise SystemExit(f"{path}: not a MIDI file")
    _, ntr, div = struct.unpack(">HHH", d[8:14])
    if div & 0x8000:
        raise SystemExit("SMPTE time: not supported")
    p, ev, tempo = 14, [], []
    for _ in range(ntr):
        ln = struct.unpack(">I", d[p + 4:p + 8])[0]
        q, end, tick, rs = p + 8, p + 8 + ln, 0, 0
        while q < end:
            v = 0
            while True:
                b = d[q]; q += 1; v = v << 7 | b & 0x7F
                if not b & 0x80:
                    break
            tick += v
            b = d[q]
            if b == 0xFF:
                typ, n = d[q + 1], d[q + 2]
                if typ == 0x51:
                    tempo.append((tick, int.from_bytes(d[q + 3:q + 3 + n], "big")))
                q += 3 + n
                continue
            if b in (0xF0, 0xF7):
                n, q = 0, q + 1
                while True:
                    c = d[q]; q += 1; n = n << 7 | c & 0x7F
                    if not c & 0x80:
                        break
                q += n
                continue
            if b & 0x80:
                rs, q = b, q + 1
            n = 1 if rs & 0xF0 in (0xC0, 0xD0) else 2
            ev.append((tick, rs, *d[q:q + n]))
            q += n
        p = end
    ev.sort(key=lambda e: e[0])
    return div, (60e6 / tempo[0][1] if tempo else 120.0), ev


def find_repeats(ev, six, track):
    """the rolls: per track, its strikes (the notes started on a MIDI clock) the same notes at an even spacing s of
    clocks (not a row's: s 1..12, not 6 or 12), the first on a row, until the next would fall past a row the last's is
    in; each one note (the first's, held to the last's end) and its repeat. The events without the others' notes."""
    clk = six / 6
    on = {}                                      # (track, clock) -> {note: event index}
    for i, (t, st, *d) in enumerate(ev):
        if st & 0xF0 == 0x90 and d[1] and st & 15 in track:
            on.setdefault((track[st & 15], round(t / clk)), {})[d[0]] = i
    def off_of(i):                               # the note-off that ends event i's note
        t0, st, n = ev[i][0], ev[i][1], ev[i][2]
        for j in range(i + 1, len(ev)):
            t, s2, *d = ev[j]
            if s2 & 15 == st & 15 and d and d[0] == n and (s2 & 0xF0 == 0x80 or (s2 & 0xF0 == 0x90 and not d[1])):
                return j
        return None
    rolls, drop = [], set()
    for tr in sorted({k[0] for k in on}):
        cl = sorted(c for k, c in on if k == tr)
        i = 0
        while i < len(cl):
            c0, best = cl[i], None
            if c0 % 6 == 0:
                for sp in range(1, 13):
                    if sp % 6 == 0:
                        continue
                    k, notes = 0, set(on[(tr, c0)])
                    while ((tr, c0 + (k + 1) * sp) in on and set(on[(tr, c0 + (k + 1) * sp)]) == notes
                           and not any((tr, c) in on for c in range(c0 + k * sp + 1, c0 + (k + 1) * sp))):
                        k += 1   # (the same notes at the spacing, nothing of the track between)
                    while k and c0 + (k + 1) * sp < (c0 + k * sp) // 6 * 6 + 6:   # (the next before the next row)
                        k -= 1
                    if k and (not best or k * sp > best[1] * best[0]):
                        best = (sp, k)
            if not best:
                i += 1
                continue
            sp, k = best
            last = c0 + k * sp
            for m in range(1, k + 1):
                for n, j in on[(tr, c0 + m * sp)].items():
                    drop.add(j)
                    o = off_of(j)
                    if o is not None:
                        drop.add(o)
            for n, j in on[(tr, c0)].items():    # the first held to the last's end
                o, ol = off_of(j), off_of(on[(tr, last)][n])
                if o is not None and ol is not None:
                    drop.add(o)
                    ev.append((ev[ol][0], 0x80 | ev[o][1] & 15, n, 0))
            rolls.append((tr, c0 // 6, sp, last // 6 + 1))
            i = cl.index(last) + 1
    ev = [e for j, e in enumerate(ev) if j not in drop]
    ev.sort(key=lambda e: e[0])
    return ev, rolls


def convert(a):
    L = LAYOUTS[a.layout]
    chans = [int(c) - 1 for c in a.channels.split(",")]
    drums = {int(c) - 1 for c in a.drums.split(",") if c}
    if len(chans) > L["tracks"]:
        raise SystemExit(f"{len(chans)} channels, the layout has {L['tracks']} tracks")
    div, bpm, ev = read_midi(a.midi)
    six = div // 4
    rows_bar = 16
    track = {c: i for i, c in enumerate(chans)}
    ev, rolls = find_repeats(ev, six, track) if L["fx"] and not a.no_repeat else (ev, [])
    ccs = [int(c) for c in a.cc.split(",") if c]
    last = max(e[0] for e in ev)
    n_rows = (last + six - 1) // six + 1
    n_bars = (n_rows + rows_bar - 1) // rows_bar
    # the notes: on the grid; per track the chords, and where they end
    cells = {}                                   # (row, track) -> dict(notes, vel, fx)
    held = {t: {} for t in range(len(chans))}    # track -> {note: start row}
    ends = {t: [] for t in range(len(chans))}
    lost = dict(chord=0, cut=0)
    dtr = {track[c] for c in drums if c in track}
    for t, st, *d in ev:
        ch = st & 15
        if ch not in track:
            continue
        tr, kind = track[ch], st & 0xF0
        if kind == 0x90 and d[1]:
            r = round(t / six)
            c = cells.setdefault((r, tr), dict(notes=[], vel=0, fx={}))
            if len(c["notes"]) < L["notes"]:
                if d[0] not in c["notes"]:
                    c["notes"].append(d[0])
            else:
                lost["chord"] += 1
            c["vel"] = max(c["vel"], d[1])
            if tr not in dtr:
                lost["cut"] += sum(1 for n, r0 in held[tr].items() if r0 < r)
                held[tr] = {n: r0 for n, r0 in held[tr].items() if r0 == r}
                held[tr][d[0]] = r
        elif kind == 0x80 or (kind == 0x90 and not d[1]):
            if d[0] in held[tr]:
                r = max(round(t / six), held[tr][d[0]] + 1)
                del held[tr][d[0]]
                if not held[tr]:
                    ends[tr].append(r)
    for t, st, *d in ev:                         # the file's program changes: a PC in their row's FX, where they stand
        if st & 0xF0 == 0xC0 and st & 15 in track:
            cells.setdefault((round(t / six), track[st & 15]), dict(notes=[], vel=0, fx={}))["fx"][PC] = d[0]
    for tr, rs in ends.items():                  # an OFF where the track's notes end and nothing starts
        for r in rs:
            c = cells.get((r, tr))
            if not c or not c["notes"]:
                cells.setdefault((r, tr), dict(notes=[], vel=0, fx={}))["off"] = True
    for tr, r, sp, stop in rolls:                # the repeats: on the first's row; stopped where nothing else does
        cells.setdefault((r, tr), dict(notes=[], vel=0, fx={}))["fx"][RPT] = sp
        c = cells.get((stop, tr))
        if not c or not (c["notes"] or c.get("off")):
            cells.setdefault((stop, tr), dict(notes=[], vel=0, fx={}))["fx"][RPT] = 0
    # the CCs: the value in force at each row (by the row's middle), each bar starting with it
    state, prev = {}, {}
    once = {int(c) for c in (a.once or "").split(",") if c}
    for t, st, *d in ev:                         # --once: as they come, on their row, not a state each bar repeats
        if st & 0xF0 == 0xB0 and st & 15 in track and d[0] in once:
            cells.setdefault((round(t / six), track[st & 15]), dict(notes=[], vel=0, fx={}))["fx"][d[0]] = d[1]
    cc_ev = sorted((t, track[st & 15], d[0], d[1]) for t, st, *d in ev
                   if st & 0xF0 == 0xB0 and st & 15 in track and d[0] in ccs and d[0] not in once)
    k = 0
    for r in range(n_rows):
        while k < len(cc_ev) and cc_ev[k][0] < r * six + six // 2:
            _, tr, num, val = cc_ev[k]
            state[(tr, num)] = val
            k += 1
        for (tr, num), val in state.items():
            if r % rows_bar == 0 or prev.get((tr, num)) != val:
                cells.setdefault((r, tr), dict(notes=[], vel=0, fx={}))["fx"][num] = val
            prev[(tr, num)] = val
    # the cells' bytes, a bar a pattern
    def cell_bytes(c):
        n = [0] * L["notes"]
        if c and c.get("notes"):
            for i, x in enumerate(sorted(c["notes"])):
                n[i] = x
        elif c and c.get("off"):
            n[0] = OFF
        fx = []
        for num in sorted((c or {}).get("fx", {}), key=lambda x: -2 if x == PC else -1 if x == RPT else ccs.index(x) if x in ccs else 99):
            fx.append((num, c["fx"][num]))
        if len(fx) > L["fx"]:
            raise SystemExit(f"a cell with {len(fx)} FX, the layout has {L['fx']} slots: fewer --cc")
        fx += [(0, 0)] * (L["fx"] - len(fx))
        return bytes(n + [c["vel"] if c and c.get("notes") else 0] + [b for f in fx for b in f])
    cell_size = L["notes"] + 1 + 2 * L["fx"]
    pats, order = [], []
    # the first pattern: the program, the level and the --set CCs of each track, as many rows as they need
    pcs = [int(x) for x in a.pc.split(",")] if a.pc else []
    lvs = [int(x) for x in a.level.split(",")] if a.level else []
    sets = {}
    for item in (a.set or "").split(","):
        if item:
            tr, kv = item.split(":")
            num, val = kv.split("=")
            if not 1 <= int(tr) <= L["tracks"] or not 0 <= int(num) <= 127 or not 0 <= int(val) <= 127:
                raise SystemExit(f"--set {item}: TRACK (1..{L['tracks']}):CC=VALUE (0..127)")
            sets.setdefault(int(tr) - 1, []).append((int(num), int(val)))
    fxs = []
    for tr in range(L["tracks"]):
        fx = []
        if tr < len(pcs) and pcs[tr] >= 0:
            fx.append((PC, pcs[tr]))
        if tr < len(lvs) and lvs[tr] >= 0:
            fx.append((7, lvs[tr]))
        if tr == 0 and a.swing:                  # (swing: every track's, from the song's first row)
            if not 50 <= a.swing <= 75:
                raise SystemExit("--swing: 50 (straight) .. 75")
            fx.append((SWG, a.swing))
        fxs.append(fx + sets.get(tr, []))
    srows = max(1, -(-max(len(f) for f in fxs) // L["fx"]))
    if srows > L["rows"]:
        raise SystemExit(f"--set: more than {L['rows']} rows of setup")
    setup = bytearray()
    for r in range(srows):
        for tr in range(L["tracks"]):
            fx = fxs[tr][r * L["fx"]:(r + 1) * L["fx"]]
            fx += [(0, 0)] * (L["fx"] - len(fx))
            setup += bytes([0] * L["notes"] + [0] + [b for f in fx for b in f])
    if any(fxs):
        pats.append((srows, bytes(setup) + bytes(cell_size * L["tracks"] * (L["rows"] - srows))))
        order.append(0)
    for b in range(n_bars):
        body = b"".join(cell_bytes(cells.get((b * rows_bar + r, tr))) for r in range(rows_bar) for tr in range(L["tracks"]))
        key = (rows_bar, body)
        if key not in pats:
            pats.append(key)
        order.append(pats.index(key))
    if len(pats) > L["pats"]:
        raise SystemExit(f"{len(pats)} patterns, the layout has {L['pats']}: the song does not fit")
    if len(order) > L["order"]:
        raise SystemExit(f"{len(order)} places, the layout has {L['order']}")
    # the song, as tracker.h lays it out
    song = bytearray(struct.pack("<IBBBB", L["magic"], max(40, min(240, round(a.bpm or bpm))), len(order), 0xFF, 0))
    song += bytes([pats[i][0] if i < len(pats) else L["rows"] for i in range(L["pats"])])
    song += bytes(order + [0] * (L["order"] - len(order)))
    for i in range(L["pats"]):
        song += pats[i][1] if i < len(pats) else bytes(cell_size * L["tracks"] * L["rows"])
    song += bytes(L["words"] * WLEN)
    raw = len(song)
    if L["packed"]:
        z, i = bytearray(struct.pack("<II", 0x315A5256, len(song))), 0
        while i < len(song):
            if song[i]:
                z.append(song[i]); i += 1
                continue
            j = i
            while j < len(song) and not song[j] and j - i < 255:
                j += 1
            z += bytes([0, j - i]); i = j
        song = z
    banks = [bytes(song[i:i + BANK]) for i in range(0, len(song), BANK)]
    if len(banks) > L["max_banks"]:
        raise SystemExit(f"{len(song)} bytes: more than {L['max_banks']} banks")
    entries = [dict(name=a.module, idx=L["idx"] + i, version=a.version, data=b) for i, b in enumerate(banks)]
    Path(a.o).write_bytes(hd.hbk_pack(entries))
    print(f"{a.o}: {a.module}, {round(bpm)} BPM, {n_bars} bars, {len(pats)} patterns of {L['pats']}, {len(order)} places, "
          f"{raw} bytes{f' (packed {len(song)})' if L['packed'] else ''} in {len(banks)} bank(s) (idx {L['idx']}..{L['idx'] + len(banks) - 1}); notes beyond "
          f"{L['notes']} a cell: {lost['chord']}, notes ended early by the next: {lost['cut']}, repeats: {len(rolls)}")
    return dict(patterns=len(pats), bytes=len(song), banks=len(banks), lost=lost)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("midi")
    ap.add_argument("-o", required=True)
    ap.add_argument("--module", required=True, help="the module the song is for (the banks' owner): VARIA, BAND ...")
    ap.add_argument("--layout", choices=sorted(LAYOUTS), default="pack")
    ap.add_argument("--channels", default="1,2,3,4,10", help="the MIDI channels, in track order (1..16)")
    ap.add_argument("--drums", default="10", help="the channels that are drums (no OFFs)")
    ap.add_argument("--cc", default="11,74", help="the CCs kept, in FX slot order")
    ap.add_argument("--once", help="CCs that are events, not a state: each on its row as it comes, never repeated at a "
                    "bar's start (VARIA's drum CCs 14, 20..30); give them in --cc too, for their order in a cell")
    ap.add_argument("--pc", help="a program change each track first (-1: none)")
    ap.add_argument("--level", help="CC 7 each track first (-1: none)")
    ap.add_argument("--set", help="more CCs first: TRACK:CC=VALUE,... (tracks from 1)")
    ap.add_argument("--bpm", type=float, help="the tempo (default: the file's)")
    ap.add_argument("--swing", type=int, help="swing (SWG), every track's: %% of a row pair the even row lasts (50 straight .. 75)")
    ap.add_argument("--no-repeat", action="store_true", help="no repeats (RPT): every note on the grid")
    ap.add_argument("--version", type=int, default=0, help="the module's version in the .hbk (0: not known)")
    convert(ap.parse_args())


if __name__ == "__main__":
    main()
