#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""BAND (modules/band): four parts (ENSEMBLE, ARP 2600, MINIPOPS, FXBOX) on their own channels, with PLAY
(modules/play) across them, in fm1-live. PLAY deployed, then BAND on it (it plays from power-on); each case plays by
the keys and checks the USB-MIDI out's channels (MIDI CH ALL: the unit's notes go out on the part's channel) and the
sound.

    FM1_LIVE=<fm1-live with FM1_ADC_QUIET> python3 tests/band_test.py [--board fm1|smk37] [CASE...]
"""
import argparse
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import golden  # noqa: E402
import play_test  # noqa: E402
from play_test import check, failures  # noqa: E402

ENS, ARP, POPS, FX = 0, 1, 9, 10                # the parts' channels (modules/band/module.cfg)
N_PARTS = 4


def ons(mo, t0=0, t1=1 << 30):
    """[(ms, channel, note)] of the note ons"""
    return [(t, st & 15, d1) for t, st, d1, d2 in mo if st & 0xF0 == 0x90 and d2 and t0 <= t < t1]


def offs(mo):
    return [(t, st & 15, d1) for t, st, d1, d2 in mo if st & 0xF0 == 0x80 or (st & 0xF0 == 0x90 and not d2)]


def hanging(mo):
    """notes on (channel, note) not ended by the end"""
    on = {}
    for t, st, d1, d2 in mo:
        k = (st & 15, d1)
        if st & 0xF0 == 0x90 and d2:
            on[k] = on.get(k, 0) + 1
        elif st & 0xF0 in (0x80, 0x90):
            on[k] = on.get(k, 0) - 1
    return sorted(k for k, n in on.items() if n > 0)


def peak(pcm, ms, t0, t1):
    """the loudest sample of the USB audio between t0 and t1 (ms of the run, `ms` long: the USB audio starts later,
    with the computer's USB, and ends with the run)"""
    s = struct.unpack(f"<{len(pcm) // 2}h", pcm)
    late = ms - len(s) / 2 / 44.1
    a, b = max(0, int((t0 - late) * 44.1) * 2), max(0, int((t1 - late) * 44.1) * 2)
    return max((abs(v) for v in s[a:b]), default=0)


class Band(play_test.Play):
    def __init__(self, board):
        super().__init__(board)
        self.flash = board.flash_for(golden.SRC / "build" / "modules" / "band.dock", started=r"band: ENSEMBLE",
                                     base=self.flash)

    def run(self, keys, ms, usb=()):
        pcm, mo, log = self.b.live(ms, ",".join(keys), self.copy(), usb)
        self.pcm, self.ms = pcm, ms
        self.enc_dir = {}
        return mo, log

    def tap(self, k, t, ms=120):
        return [f"{t}:{self.key(k)}", f"{t + ms}:{self.key(k)}^"]

    def front(self, t):
        """SEL (SCALE): the next part in front"""
        return [f"{t}:{self.sel}", f"{t + 50}:{self.sel}^"]

    def tracker(self, t):
        """SEL past the parts: the tracker's page"""
        return [k for i in range(N_PARTS) for k in self.front(t + 400 * i)]

    def btn(self, b, t):
        return [f"{t}:{b}", f"{t + 50}:{b}^"]

    def quick(self, b, t):
        """HOME held + b (b 300 ms after HOME: on the SMK-37 the main loop can be 100 ms and more in a screen's
        drawing, and a button that comes in the same pass as HOME is handled before HOME opened the list)"""
        return [f"{t}:{self.home}", f"{t + 300}:{b}", f"{t + 350}:{b}^", f"{t + 450}:{self.home}^"]


def case_parts(p):
    """the keys play the part in front, on its channel; SEL the next (after FXBOX the tracker's page: its first
    track, ENSEMBLE); MIDI in on 10 (USB-MIDI) strikes the drums"""
    keys = p.tap(0, 1500) + p.front(2000) + p.tap(4, 2500) + p.front(3000) + p.tap(7, 3500) + p.front(4000)
    keys += p.tap(0, 4500) + p.front(5000) + p.tap(0, 5500)
    mo, log = p.run(keys, 7500, usb=["6500:992464", "6600:892400"])
    on = [(c, n) for t, c, n in ons(mo, 1400)]
    check("parts", on == [(ENS, 53), (ARP, 57), (POPS, 60), (FX, 53), (ENS, 53)] and not hanging(mo),
          f"keys out {[(c + 1, n) for c, n in on]}; left on {hanging(mo)}")
    quiet, drum = peak(p.pcm, p.ms, 6200, 6480), peak(p.pcm, p.ms, 6500, 6800)
    check("drum by MIDI", drum > 2000 and drum > 4 * quiet, f"MIDI ch 10 note 36: peak {drum} (before {quiet})")
    sound = [peak(p.pcm, p.ms, t, t + 400) for t in (1500, 2500, 3500, 4500)]
    check("parts sound", all(v > 1000 for v in sound[:3]) and sound[3] > 500,   # (FXBOX's F3: RISE, on the quiet pings)
          f"peaks {sound} (ENSEMBLE, ARP 2600, MINIPOPS, FXBOX)")


def case_arp_part(p):
    """HOME + ARP in ARP 2600 (channel 2): a held chord arpeggiates there; MINIPOPS in front (SEL) plays its keys as
    they are, on 10, while the arpeggio goes on on 2"""
    keys = p.front(1000) + p.quick(p.arp, 1200)
    t0 = 2000
    keys += [f"{t0}:{p.key(0)}", f"{t0 + 2}:{p.key(4)}", f"{t0 + 4}:{p.key(7)}"]
    keys += p.front(3000) + p.tap(12, 3300) + p.tap(14, 3700)
    keys += [f"{t0 + 2500}:{p.key(0)}^", f"{t0 + 2502}:{p.key(4)}^", f"{t0 + 2504}:{p.key(7)}^"]
    keys += p.front(5000) + p.front(5100) + p.front(5200) + p.front(5300) + p.quick(p.arp, 5500)   # (round to ENSEMBLE)
    mo, log = p.run(keys, 6200)
    arp = [(t, n) for t, c, n in ons(mo, t0, t0 + 2500) if c == ARP]
    gaps = sorted({b - a for (a, _), (b, _) in zip(arp, arp[1:])})
    pops = [(c, n) for t, c, n in ons(mo, 3250, 4000) if c != ARP]
    later = [n for t, c, n in ons(mo, t0 + 2650)]
    check("arp on its part", len(arp) >= 16 and len({n for _, n in arp}) == 3 and gaps and max(gaps) - min(gaps) <= 8
          and pops == [(POPS, 65), (POPS, 67)] and not later and not hanging(mo),
          f"ch 2 {len(arp)} notes {[n for _, n in arp[:6]]}..., gaps {gaps}; MINIPOPS' keys {[(c + 1, n) for c, n in pops]}; "
          f"after letting go {later}; left on {hanging(mo)}")


def case_seq_parts(p):
    """HOME + REC: steps on each part, a lane each (ENSEMBLE 1 step, SEL, ARP 2600 2, SEL, MINIPOPS 3); HOME + PLAY:
    the lanes play at once, each over its own length (together they go round in 6); HOME + PLAY: they stop"""
    keys = p.quick(p.rec, 1000)
    keys += p.tap(0, 1600) + p.front(1800) + p.tap(4, 2000) + p.tap(7, 2200) + p.front(2400)
    keys += p.tap(7, 2600) + p.tap(9, 2800) + p.tap(11, 3000)
    keys += p.quick(p.play, 3700) + p.quick(p.play, 5800)   # (after the redraw that ends SEL's banner, 3.3 s)
    mo, log = p.run(keys, 6800)
    rec = [(c, n) for t, c, n in ons(mo, 1500, 3300)]
    steps = {}                                  # the notes of each step, by its time (a step's within 5 ms)
    for t, c, n in ons(mo, 3800, 5800):
        k = next((k for k in steps if abs(k - t) <= 5), t)
        steps.setdefault(k, set()).add((c, n))
    got = [steps[k] for k in sorted(steps)]
    lanes = [(ENS, [53]), (ARP, [57, 60]), (POPS, [60, 62, 64])]
    want = [{(c, ns[i % len(ns)]) for c, ns in lanes} for i in range(len(got))]
    after = ons(mo, 6100)
    check("seq on parts", rec == [(ENS, 53), (ARP, 57), (ARP, 60), (POPS, 60), (POPS, 62), (POPS, 64)]
          and len(got) >= 10 and got == want and not after and not hanging(mo),
          f"recorded {[(c + 1, n) for c, n in rec]}; steps {[sorted((c + 1, n) for c, n in g) for g in got[:6]]}...; "
          f"{len(got)} steps; after stop {after}; left on {hanging(mo)}")


def case_tracker(p):
    """SEL to the tracker's page (after the three parts), REC: edit. ENSEMBLE's track: a chord in row 0; SELECT: ARP
    2600's, PRESETS back to row 0: 57 60 62 in rows 0..2; MINIPOPS': 60 in row 0, SEQ (a rest), 62 in row 2. PLAY: the
    rows go out at 120 BPM (125 ms a row), each on its part's channel, round again after the 16 rows (2 s); PLAY: stop,
    nothing left on"""
    e = lambda t, enc, d: [p.turn(t, enc, d)]
    keys = p.tracker(800)
    keys += p.btn(p.rec, 2600)
    keys += [f"2800:{p.key(0)}", f"2800:{p.key(4)}", f"2800:{p.key(7)}", f"2900:{p.key(0)}^", f"2900:{p.key(4)}^",
             f"2900:{p.key(7)}^"]
    keys += e(3100, p.e_sel, 1) + e(3200, p.e_pre, -1) + p.tap(4, 3300) + p.tap(7, 3500) + p.tap(9, 3700)
    keys += e(3900, p.e_sel, 1) + e(4000, p.e_pre, -3) + p.tap(7, 4100) + p.btn(p.seqb, 4300) + p.tap(9, 4500)
    keys += p.btn(p.rec, 4700) + p.btn(p.play, 5000) + p.btn(p.play, 9300)
    mo, log = p.run(keys, 10000)
    got = ons(mo, 5000, 9300)
    t0 = got[0][0] if got else 0
    rows = {}
    for t, c, n in got:
        rows.setdefault(round((t - t0) / 125), set()).add((c, n))
    want = {0: {(ENS, 53), (ENS, 57), (ENS, 60), (ARP, 57), (POPS, 60)}, 1: {(ARP, 60)}, 2: {(ARP, 62), (POPS, 62)}}
    loops = [{k - 16 * i: v for k, v in rows.items() if 16 * i <= k < 16 * (i + 1)} for i in range(2)]
    # MIDI out is only ever late (the main loop sends what a block played), so the grid is where the earliest notes
    # put it; the first row may wait for the redraw PLAY starts (on the SMK-37 some 20 ms), the rest within 8 ms (a block, and the main loop drawing;
    # on the SMK-37 a note now and then waits 8-10 ms for the host's loop, main as well: 12 there)
    off = [(t - t0) - 125 * round((t - t0) / 125) for t, c, n in got]
    base = min(off, default=0)
    first = [o - base for (t, c, n), o in zip(got, off) if t - t0 < 60]
    dev = sorted({o - base for (t, c, n), o in zip(got, off) if t - t0 >= 60})
    exact = all(d <= (12 if p.b.name == "smk37" else 8) for d in dev) and all(d <= 25 for d in first)
    after = ons(mo, 9400)
    check("tracker", loops[0] == want and loops[1] == want and exact and not after and not hanging(mo),
          f"rows {sorted((k, sorted((c + 1, n) for c, n in v)) for k, v in rows.items())[:6]}...; the first row late by {sorted(set(first))}, the rest by "
          f"{dev} ms; after stop {after}; left on {hanging(mo)}")


def case_tracker_time(p, track=2, key=7, name="tracker time"):
    """the tracker's time in the sound: MINIPOPS' track, a hit in rows 0, 4, 8, 12 (SEQ the rows between); played,
    each hit starts 500 ms (22050 samples) after the one before, within the 32-frame grid"""
    keys = p.tracker(800) + p.btn(p.rec, 2600) + [p.turn(2700, p.e_sel, track)]
    t = 2900
    for r in range(4):
        keys += p.tap(key, t, 60)
        t += 150
        for _ in range(3):
            keys += p.btn(p.seqb, t)
            t += 100
    keys += p.btn(p.rec, t) + p.btn(p.play, t + 600)
    play_at = t + 600
    p.run(keys, play_at + 3000)
    x = struct.unpack(f"<{len(p.pcm) // 2}h", p.pcm)[0::2]
    late = p.ms - len(x) / 44.1
    a = max(0, int((play_at + 50 - late) * 44.1))
    seg = [abs(v) for v in x[a:]]
    top = max(seg, default=0)
    hits, quiet = [], 0
    for i, v in enumerate(seg):
        if v >= top * 0.02 and quiet >= 4000:   # (a hit's start: the first sample over 2 % after 90 ms of quiet)
            hits.append(i)
        quiet = quiet + 1 if v < top * 0.02 else 0
    gaps = [b - a for a, b in zip(hits, hits[1:])]
    check(name, len(gaps) >= 4 and all(abs(g - 22050) <= 32 for g in gaps),
          f"{len(hits)} hits, gaps {gaps} samples (22050 = 500 ms)")


def case_tracker_clock(p):
    """MIDI clock (USB): start (FA) plays the tracker's pattern, its rows at 6 clocks each (100 BPM: 25 ms a clock,
    150 ms a row, not the tracker's own 120 BPM), stop (FC) ends it with nothing left on"""
    keys = p.tracker(800) + p.btn(p.rec, 2600) + [p.turn(2700, p.e_sel, 1)]
    t = 2900
    for k in (0, 4, 7, 9):                      # ARP 2600's track: a note in each of rows 0..3
        keys += p.tap(k, t, 60)
        t += 200
    keys += p.btn(p.rec, t)
    start = t + 500
    usb = [f"{start}:fa"] + [f"{start + 2 + 25 * i}:f8" for i in range(120)] + [f"{start + 25 * 120}:fc"]
    mo, log = p.run(keys, start + 3600, usb=usb)
    got = [(tt, n) for tt, c, n in ons(mo, start, start + 25 * 120) if c == ARP]
    gaps = [b[0] - a[0] for a, b in zip(got, got[1:])]
    after = ons(mo, start + 25 * 120 + 100)
    check("tracker by clock", [n for _, n in got[:4]] == [53, 57, 60, 62] and gaps and all(abs(g - 150) <= 7 for g in gaps[:3])
          and not after and not hanging(mo),
          f"ARP 2600 {[n for _, n in got[:6]]}..., gaps {gaps[:6]} ms; after stop {after}; left on {hanging(mo)}")


def case_tracker_pc(p):
    """a program change from the tracker (K7 left from none: PC, K8 the program): ARP 2600's track, a note in row 0
    with PC 5; played, each time round the program goes out on its channel just before the note"""
    keys = p.tracker(800) + p.btn(p.rec, 2600) + [p.turn(2700, p.e_sel, 1)] + p.tap(4, 2900, 60)
    keys += [p.turn(3100, p.e_pre, -1), p.turn(3300, p.e_k3, -1), p.turn(3500, p.e_k4, 5)]
    keys += p.btn(p.rec, 4000) + p.btn(p.play, 4400) + p.btn(p.play, 8600)
    mo, log = p.run(keys, 9200)
    out = [(t, st, d1) for t, st, d1, d2 in mo if t >= 4400 and st & 0xF0 in (0xC0, 0x90) and (st & 0xF0 != 0x90 or d2)]
    pairs = [(a, b) for a, b in zip(out, out[1:]) if a[1] == 0xC0 | ARP and b[1] == 0x90 | ARP]
    check("tracker pc", len(pairs) >= 2 and all(a[2] == 5 and b[2] == 57 and b[0] - a[0] <= 1 for a, b in pairs),
          f"out {[(t, hex(st), d) for t, st, d in out[:6]]}")


def case_mix(p):
    """the MIX page (SEL past the tracker): KNOB3 is MINIPOPS' level. A drum hit by MIDI (channel 10) at 100 %, at
    50 % (a square law: a quarter of it) and at 0 % (nothing); the level is kept over a restart of the run"""
    keys = p.tracker(800) + p.front(800 + 400 * N_PARTS)
    keys += [p.turn(3200, p.e_k3, -25), p.turn(4700, p.e_k3, -25)]
    usb = ["2800:992464", "2900:892400", "4000:992464", "4100:892400", "5500:992464", "5600:892400"]
    mo, log = p.run(keys, 6200, usb=usb)
    full, half, none = (peak(p.pcm, p.ms, t, t + 400) for t in (2800, 4000, 5500))
    check("mix", full > 2000 and abs(half / full - 0.25) < 0.05 and none < 50,
          f"MINIPOPS by MIDI: 100 % {full}, 50 % {half} ({half / max(full, 1):.2f} of it), 0 % {none}")


def case_fxbox(p):
    """FXBOX in front (SEL three times), ORRERY's layout from F3: D4, a white key, is DROPS DOWN (a gesture: drops
    down the pentatonic, 60 ms apart, still striking when one drop alone has died away); G#3 a DROP (one hit); F#3
    held the wind's gust (it swells while held); MIDI in on 11 below F3 (F2) the ALGORITHM sound (BUBBLE), cut at its
    note-off. Nothing left on."""
    keys = p.front(1000) + p.front(1200) + p.front(1400)
    keys += p.tap(9, 2000, 60) + p.tap(3, 3500, 60) + p.tap(1, 4500, 1500)
    mo, log = p.run(keys, 11500, usb=["10500:9a2964", "10800:8a2900"])
    on = [(c, n) for t, c, n in ons(mo, 1900)]
    pk = lambda a, b: peak(p.pcm, p.ms, a, b)
    first, late, one = pk(2000, 2200), pk(2550, 2650), pk(3500, 3800)
    still, gust = pk(4300, 4500), pk(5300, 6000)
    held, cut = pk(10500, 10790), pk(10900, 11200)
    check("fxbox", on == [(FX, 62), (FX, 56), (FX, 54)] and first > 1500 and late > first // 5 and one > 1500
          and gust > 300 and gust > 4 * still and held > 1000 and cut < held // 4 and not hanging(mo),
          f"keys out {[(c + 1, n) for c, n in on]}; DROPS DOWN {first} then at 550 ms {late}; DROP {one}; gust {gust} "
          f"(before {still}); F2 by MIDI {held}, after its off {cut}; left on {hanging(mo)}")


def case_tracker_fx(p):
    """the tracker's FXBOX track (the fourth): a DROP (G#3) in rows 0, 4, 8, 12, each 500 ms after the one before"""
    case_tracker_time(p, track=3, key=3, name="tracker fxbox")


def case_tracker_gesture(p):
    """a gesture from the tracker plays on with the tracker in front (FXBOX's gestures step in its render, not in a
    main loop the pack gives only the part in front): FXBOX's track, DROPS DOWN (D4) in row 0; played, the drops go on
    past the time one drop rings"""
    keys = p.tracker(800) + p.btn(p.rec, 2600) + [p.turn(2700, p.e_sel, 3)] + p.tap(9, 2900, 60)
    keys += p.btn(p.rec, 3300) + p.btn(p.play, 3900) + p.btn(p.play, 5500)
    mo, log = p.run(keys, 6500)
    got = [t for t, c, n in ons(mo, 3900, 5500) if c == FX]
    t0 = got[0] if got else 3900
    first, late = peak(p.pcm, p.ms, t0, t0 + 200), peak(p.pcm, p.ms, t0 + 550, t0 + 650)
    check("tracker gesture", got and first > 1500 and late > first // 5,
          f"FXBOX's row at {[t - 3900 for t in got]} ms; drops {first}, at 550 ms {late}")


CASES = {"parts": case_parts, "arp_part": case_arp_part, "seq_parts": case_seq_parts, "tracker": case_tracker, "tracker_time": case_tracker_time, "tracker_clock": case_tracker_clock, "fxbox": case_fxbox,
         "tracker_fx": case_tracker_fx, "tracker_gesture": case_tracker_gesture,
         "tracker_pc": case_tracker_pc, "mix": case_mix}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cases", nargs="*")
    ap.add_argument("--board", default="fm1")
    a = ap.parse_args()
    p = Band(golden.Board(a.board))
    for n in a.cases or CASES:
        CASES[n](p)
    print("all passed" if not failures else f"{len(failures)} failed: {', '.join(failures)}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
