#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""PLAY, the input stage (modules/play, docs/INPUT-PLAN.md 10), in fm1-live: deployed once (tests/golden.py's
flash_for), then each case sets its page by the keys and plays, and checks the USB-MIDI out (with its times).

    FM1_LIVE=<fm1-live with FM1_ADC_QUIET> python3 tests/play_test.py [--board fm1|smk37] [CASE...]
"""
import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import golden  # noqa: E402

SRC = golden.SRC
P_ARP, P_RATE, P_OCT, P_GATE, P_LATCH, P_SEQ, P_STEPS, P_SRATE, P_SKEYS, P_SCALE, P_ROOT, P_TEMPO = range(12)
N_OPTS_HOST, HX_BUILT = 11, 1                   # dock.c: the host's OPTIONS lines, then BLUETOOTH, then the stage's
failures = []


def check(case, ok, why):
    print(f"  {'ok  ' if ok else 'FAIL'} {case}: {why}")
    if not ok:
        failures.append(case)


class Play:
    def __init__(self, board):
        self.b = board
        self.n_mods = 1 + len(board.builtins())
        self.flash = board.flash_for(SRC / "build" / "modules" / "play.dock", started=r"stage started")
        self.key = (lambda n: str(14 + n)) if board.name == "fm1" else (lambda n: f"k{5 + n}")
        self.sel = "3" if board.name == "fm1" else "scale"
        self.home = "8" if board.name == "fm1" else "patch"
        self.arp = "10" if board.name == "fm1" else "arp"
        self.rec = "13" if board.name == "fm1" else "seq_rec"
        self.play = "12" if board.name == "fm1" else "seq_play"
        self.seqb = "11" if board.name == "fm1" else "seq"
        # the encoders as fm1-live numbers them: the FM-1's SELECT 0, ALGORITHM 1, PRESETS 6; the SMK-37's are its
        # knobs K1..K8 (0..7): K2 SELECT, K3 ALGORITHM, K4 PRESETS (K1 is MASTER)
        self.e_sel, self.e_algo, self.e_pre = ("e0", "e1", "e6") if board.name == "fm1" else ("e1", "e2", "e3")
        self.e_k3, self.e_k4 = ("e4", "e5") if board.name == "fm1" else ("e6", "e7")   # (KNOB3, KNOB4: K7, K8 there)
        self.enc_dir = {}

    def turn(self, t, enc, d):
        """encoder enc by d detents at t. The SMK-37's decoder (smk_input.h, the stock one's 3-state window) misses
        the first transition of a turn that starts from rest or goes the other way: that detent counts 3 of its 4,
        so one more is turned then (the FM-1's counts every detent)"""
        s = 1 if d > 0 else -1
        if self.b.name != "fm1" and self.enc_dir.get(enc) != s:
            d += s
        self.enc_dir[enc] = s
        return f"{t}:{enc}:{d:+d}"

    def page(self, sets, at=700):
        """the key script that opens PLAY's page, turns each line k by d [(k, d)], SEL on [(k, 'sel')], then back
        out (HOME twice); and when it ends"""
        h, s, t = self.home, self.sel, at
        out = [f"{t}:{h}", f"{t + 50}:{h}^", self.turn(t + 200, self.e_pre, self.n_mods + N_OPTS_HOST + HX_BUILT),
               f"{t + 400}:{s}", f"{t + 450}:{s}^"]
        t, row = t + 600, 0
        for k, d in sets:
            if k != row:
                out.append(self.turn(t, self.e_pre, k - row))
                row, t = k, t + 100
            if d == "sel":
                out += [f"{t}:{s}", f"{t + 50}:{s}^"]
            else:
                out.append(self.turn(t, self.e_algo, d))
            t += 150
        out += [f"{t}:{h}", f"{t + 50}:{h}^", f"{t + 200}:{h}", f"{t + 250}:{h}^"]
        return out, t + 400

    def run(self, keys, ms, usb=()):
        pcm, mo, log = self.b.live(ms, ",".join(keys), self.copy(), usb)
        self.enc_dir = {}                       # (the next run boots afresh: its encoders at rest)
        return mo, log

    def copy(self):
        import shutil
        import tempfile
        d = Path(tempfile.mkdtemp())
        shutil.copy(self.flash, d / "flash.bin")
        return d / "flash.bin"


def ons(mo, t0=0):
    return [(t, d1) for t, st, d1, d2 in mo if st & 0xF0 == 0x90 and d2 and t >= t0]


def offs(mo, t0=0):
    return [(t, d1) for t, st, d1, d2 in mo if (st & 0xF0 == 0x80 or (st & 0xF0 == 0x90 and not d2)) and t >= t0]


def case_arp_up(p):
    """ARP UP at 1/16, 120 BPM: three keys held 2 s give their notes in turn, 125 ms apart, each ended before the next"""
    keys, t = p.page([(P_ARP, 1)])
    t0 = t + 300
    keys += [f"{t0}:{p.key(0)}", f"{t0 + 2}:{p.key(4)}", f"{t0 + 4}:{p.key(7)}",
             f"{t0 + 2000}:{p.key(0)}^", f"{t0 + 2002}:{p.key(4)}^", f"{t0 + 2004}:{p.key(7)}^"]
    mo, log = p.run(keys, t0 + 2600)
    on = ons(mo, t0)
    notes = [n for _, n in on]
    gaps = [b - a for (a, _), (b, _) in zip(on[1:], on[2:])]
    first = notes[1:4]
    up = sorted(set(notes))
    ok_order = len(up) == 3 and all(notes[i] == up[(up.index(notes[1]) + i - 1) % 3] for i in range(1, len(notes)))
    check("arp up", len(on) >= 14 and ok_order and gaps and max(abs(g - 125) for g in gaps) <= 6,
          f"{len(on)} notes {notes[:7]}..., gaps {min(gaps, default=0)}..{max(gaps, default=0)} ms")
    o = offs(mo, t0)
    last = max(m[0] for m in mo)
    check("arp ends", len(o) == len(on) and last < t0 + 2000 + 130,
          f"{len(o)} note offs for {len(on)} on, the last MIDI {last - t0} ms after the first key (let go at 2000)")
    return first


def case_arp_down_oct(p):
    """ARP DOWN over 2 OCTAVES at 1/8: two keys give 4 notes, top first, 250 ms apart"""
    keys, t = p.page([(P_ARP, 2), (P_RATE, -2), (P_OCT, 1)])
    t0 = t + 300
    keys += [f"{t0}:{p.key(0)}", f"{t0 + 2}:{p.key(7)}", f"{t0 + 2100}:{p.key(0)}^", f"{t0 + 2102}:{p.key(7)}^"]
    mo, _ = p.run(keys, t0 + 2600)
    on = ons(mo, t0)
    notes = [n for _, n in on]
    gaps = [b - a for (a, _), (b, _) in zip(on[1:], on[2:])]
    lo = min(notes) if notes else 0
    want = [lo + 19, lo + 12, lo + 7, lo]
    check("arp down 2 oct", len(notes) >= 8 and set(notes) == set(want) and
          all(notes[i + 1] == want[(want.index(notes[i]) + 1) % 4] for i in range(len(notes) - 1)) and
          max(abs(g - 250) for g in gaps) <= 6, f"{notes}, gaps {min(gaps, default=0)}..{max(gaps, default=0)} ms")


def case_latch(p):
    """LATCH: a chord let go plays on; a new chord replaces it"""
    keys, t = p.page([(P_ARP, 1), (P_LATCH, 1)])
    t0 = t + 300
    keys += [f"{t0}:{p.key(0)}", f"{t0 + 2}:{p.key(4)}", f"{t0 + 300}:{p.key(0)}^", f"{t0 + 302}:{p.key(4)}^",
             f"{t0 + 1500}:{p.key(12)}", f"{t0 + 1600}:{p.key(12)}^"]
    mo, _ = p.run(keys, t0 + 2600)
    a = {n for t, n in ons(mo) if t0 + 400 < t < t0 + 1450}
    b = {n for t, n in ons(mo) if t0 + 1700 < t < t0 + 2500}
    check("latch", len(a) == 2 and len(b) == 1 and not (a & b), f"after letting go {sorted(a)}; the next chord {sorted(b)}")


def case_scale(p):
    """SCALE MAJOR, ROOT C: the black keys snap down (C# to C), the white ones stay"""
    keys, t = p.page([(P_SCALE, 1)])
    t0 = t + 300
    tap = []
    for i, k in enumerate(range(0, 13)):        # F3 .. F4, one at a time
        tap += [f"{t0 + 150 * i}:{p.key(k)}", f"{t0 + 150 * i + 80}:{p.key(k)}^"]
    mo, _ = p.run(keys + tap, t0 + 150 * 13 + 300)
    notes = [n for _, n in ons(mo, t0)]
    major = {0, 2, 4, 5, 7, 9, 11}
    check("scale lock", len(notes) == 13 and all(n % 12 in major for n in notes) and notes == sorted(notes),
          f"F3..F4 play {notes}")
    off = [n for _, n in offs(mo, t0)]
    check("scale offs", sorted(off) == sorted(notes), f"each note ended ({len(off)} offs)")


def case_seq(p):
    """SEQ: REC three keys and a rest (SEL), then PLAY: the steps over and over at 1/16, 125 ms apart"""
    keys, t = p.page([(P_SEQ, 1)], at=700)      # REC: the page closes, the keys record
    t1 = t + 200
    keys += [f"{t1}:{p.key(0)}", f"{t1 + 80}:{p.key(0)}^", f"{t1 + 200}:{p.key(4)}", f"{t1 + 280}:{p.key(4)}^",
             f"{t1 + 400}:{p.key(7)}", f"{t1 + 480}:{p.key(7)}^"]
    k2, t2 = p.page([(P_SEQ, "sel"), (P_SEQ, 1)], at=t1 + 700)   # a rest, then PLAY
    keys += k2
    mo, log = p.run(keys, t2 + 1500)
    on = ons(mo, t2)
    notes = [n for _, n in on]
    rec = [n for _, n in ons(mo, t1)][:3]
    gaps = [b - a for (a, _), (b, _) in zip(on, on[1:])]
    check("seq rec", len(rec) == 3, f"recorded keys played {rec}")
    cyc = rec * 4
    check("seq play", len(notes) >= 8 and any(notes[:6] == cyc[i:i + 6] for i in range(3)) and
          all(g in range(119, 132) or g in range(244, 257) for g in gaps),
          f"plays {notes[:8]}..., gaps {sorted(set(gaps))}")


def pick(p, name, t):
    """the key script that picks a built-in synth by name (the sine playing: a short HOME opens the list)"""
    line = 1 + p.b.builtins().index(name)
    h = p.home
    return [f"{t}:{h}", f"{t + 50}:{h}^", p.turn(t + 200, p.e_pre, line), f"{t + 400}:{h}", f"{t + 450}:{h}^"], t + 1200


def case_ask_transpose(p):
    """CS-1 (ASK): TRANSPOSE +3 moves its keys' notes, played and sent (it sends them itself)"""
    res = {}
    for tr in (0, 3):
        keys = [f"700:{p.home}", f"750:{p.home}^", p.turn(900, p.e_pre, p.n_mods + 9), p.turn(1100, p.e_algo, tr),
                f"1300:{p.home}", f"1350:{p.home}^"] if tr else []
        k2, t = pick(p, "CS-1", 1600)
        keys += k2 + [f"{t}:{p.key(0)}", f"{t + 300}:{p.key(0)}^"]
        mo, _ = p.run(keys, t + 800)
        res[tr] = [n for _, n in ons(mo, t)]
    check("ask transpose", len(res[0]) == 1 and res[3] == [res[0][0] + 3], f"CS-1's key sends {res[0]}, at +3 {res[3]}")


def case_ask_arp(p):
    """CS-1 (ASK, its play entry): ARP UP plays it, its own MIDI out sends the arpeggio, 125 ms apart"""
    keys, t = p.page([(P_ARP, 1)])
    k2, t = pick(p, "CS-1", t + 200)
    t0 = t + 300
    keys += k2 + [f"{t0}:{p.key(0)}", f"{t0 + 2}:{p.key(4)}", f"{t0 + 4}:{p.key(7)}",
                  f"{t0 + 1500}:{p.key(0)}^", f"{t0 + 1502}:{p.key(4)}^", f"{t0 + 1504}:{p.key(7)}^"]
    mo, log = p.run(keys, t0 + 2000)
    on = ons(mo, t0)
    notes = [n for _, n in on]
    gaps = [b - a for (a, _), (b, _) in zip(on, on[1:])]
    check("ask arp", len(on) >= 10 and notes[:6] == [53, 57, 60, 53, 57, 60] and max(abs(g - 125) for g in gaps) <= 6
          and len(offs(mo, t0)) == len(on), f"CS-1 sends {notes[:7]}..., gaps {min(gaps, default=0)}..{max(gaps, default=0)} ms")


def case_not_asking(p):
    """OBERVAVE (a panel synth that does not ask yet): ARP UP leaves its keys alone, PLAY's line says NOT HERE"""
    keys, t = p.page([(P_ARP, 1)])
    k2, t = pick(p, "OBERVAVE", t + 200)
    t0 = t + 300
    keys += k2 + [f"{t0}:{p.key(0)}", f"{t0 + 800}:{p.key(0)}^"]
    mo, log = p.run(keys, t0 + 1200)
    notes = [n for _, n in ons(mo, t0)]
    check("not asking", len(notes) <= 1, f"OBERVAVE's key sends {notes} (no arpeggio)")


def chord(p, t0, ms):
    return [f"{t0}:{p.key(0)}", f"{t0 + 2}:{p.key(4)}", f"{t0 + 4}:{p.key(7)}",
            f"{t0 + ms}:{p.key(0)}^", f"{t0 + ms + 2}:{p.key(4)}^", f"{t0 + ms + 4}:{p.key(7)}^"]


def case_quick(p):
    """HOME + ARP: the arpeggio on and off without the page. The sine (HOME opens the list, ARP closes it): on, a
    chord arpeggiates; again, off, the chord plays as it is. CS-1 (a panel synth: HOME held, ARP): the same, and its
    HOME does not open the list (its keys still play)"""
    h, a = p.home, p.arp
    keys = [f"700:{h}", f"900:{a}", f"950:{a}^", f"1100:{h}^"] + chord(p, 2000, 1000)
    keys += [f"3500:{h}", f"3700:{a}", f"3750:{a}^", f"3900:{h}^"] + chord(p, 5000, 1000)
    mo, _ = p.run(keys, 6500)
    on1 = [n for t, n in ons(mo) if 2000 <= t < 3100]
    on2 = [n for t, n in ons(mo) if 5000 <= t < 6100]
    check("quick sine", len(on1) >= 7 and len(set(on1)) == 3 and sorted(on2) == sorted(set(on1)),
          f"on: {on1[:7]}..., off: {on2}")
    k2, t = pick(p, "CS-1", 700)
    k2 += [f"{t}:{h}", f"{t + 100}:{a}", f"{t + 150}:{a}^", f"{t + 300}:{h}^"] + chord(p, t + 1000, 1000)
    t2 = t + 2500
    k2 += [f"{t2}:{h}", f"{t2 + 100}:{a}", f"{t2 + 150}:{a}^", f"{t2 + 300}:{h}^"] + chord(p, t2 + 1000, 1000)
    mo, _ = p.run(k2, t2 + 2500)
    on1 = [n for tt, n in ons(mo) if t + 1000 <= tt < t + 2100]
    on2 = [n for tt, n in ons(mo) if t2 + 1000 <= tt < t2 + 2100]
    check("quick panel", len(on1) >= 7 and len(set(on1)) == 3 and sorted(on2) == sorted(set(on1)),
          f"CS-1 on: {on1[:7]}..., off: {on2}")


def case_quick_seq(p):
    """HOME held + REC: record (three keys, a rest with HOME + SEQ); HOME + PLAY: it plays; HOME + PLAY: it stops"""
    h, k = p.home, p.key
    keys = [f"700:{h}", f"800:{p.rec}", f"850:{p.rec}^", f"950:{h}^"]
    keys += [f"1500:{k(0)}", f"1580:{k(0)}^", f"1700:{k(4)}", f"1780:{k(4)}^", f"1900:{k(7)}", f"1980:{k(7)}^"]
    keys += [f"2100:{h}", f"2150:{p.seqb}", f"2200:{p.seqb}^", f"2300:{h}^"]
    keys += [f"2500:{h}", f"2600:{p.play}", f"2650:{p.play}^", f"2750:{h}^"]
    keys += [f"4500:{h}", f"4600:{p.play}", f"4650:{p.play}^", f"4750:{h}^"]
    mo, _ = p.run(keys, 5500)
    rec = [n for t, n in ons(mo) if 1500 <= t < 2050]
    on = ons(mo, 2600)
    playing = [n for t, n in on if t < 4600]
    gaps = sorted({b - a for (a, _), (b, _) in zip(on, on[1:]) if b < 4600})
    after = [n for t, n in on if t > 4700]
    check("quick seq", rec == [53, 57, 60] and len(playing) >= 9 and playing[:3] in ([53, 57, 60], [57, 60, 53], [60, 53, 57])
          and gaps and set(gaps) <= set(range(119, 132)) | set(range(244, 257)) and not after,
          f"recorded {rec}; plays {playing[:7]}..., gaps {gaps}; after stop {after}")


CASES = {"quick": case_quick, "quick_seq": case_quick_seq, "arp_up": case_arp_up, "arp_down_oct": case_arp_down_oct, "latch": case_latch, "scale": case_scale,
         "seq": case_seq, "ask_transpose": case_ask_transpose, "ask_arp": case_ask_arp, "not_asking": case_not_asking}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cases", nargs="*")
    ap.add_argument("--board", default="fm1")
    a = ap.parse_args()
    p = Play(golden.Board(a.board))
    for n in a.cases or CASES:
        CASES[n](p)
    print("all passed" if not failures else f"{len(failures)} failed: {', '.join(failures)}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
