#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""MIDI in on time while the screen draws, for every synth of the page: run it for a new or changed synth.

  ./build.sh --midi-lat --only --modules none      the test build (build/fm1-dock-midilat.fwsc)
  tests/midi_late_test.py [NAME.dock ...]           measure (none: all of docs/modules); exit 1: one is late
  tests/midi_late_test.py --record [NAME.dock ...]  ... and keep the results in tests/golden/midi_late.json
  tests/midi_late_test.py --accept "why" NAME.dock  ... and let one be late, for a reason (a warning, not a failure)
  tests/midi_late_test.py --check                   no emulator, a second (CI, every pull request): each synth of
                                                    docs/modules was measured, as it is now, and is on time or
                                                    accepted; exit 1 if not

Each synth plays an arpeggio in fm1-emu (fm1-live, FM1_STRICT: the LCD and the CPU take an FM-1's time) from each of
the inputs, a note every 60 ms from each: the DIN jack, USB, and what goes BLE's way (the test build takes USB's
channel 16 for it: the emulator has no radio). First nothing is touched, then the knobs turn, then the pages change.
Four times: the notes alone; with MIDI clock on the jack; with a moving CC on USB; with both. A note is followed to
where the synth takes it:
  the host    how long each message waited until the host gave it to the synth, that none is lost, and that each
              input's order and the order over all of them is kept;
  the synth   a port (modules/lib/hb_fm1.h) has a queue of its own, read by its app: how long that kept notes and their
              ends, and that the app took every one (hbf_tr, in the .dock itself).
Either over --limit ms is late. Then what is heard, slower notes, with nothing else, with clock, with clock and CCs:
each one's first sound against the earliest the same note came in any of the three. Check the sound even when the adapter reports a short wait. A clock or CC regression
over --limit needs investigation. An estimate (a knob can change the attack): over --heard ms is a warning.

What could not be measured is never "on time": a synth with too few notes found (its own
arpeggio, a drum machine) has to be accepted, like a late one. --accept is for that very .dock: a new version is
measured and accepted again. What is on time was measured with the host's MIDI and screen code as it is now (FP; FP2, for a release)."""
import argparse
import math
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

SRC = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SRC / "tools"))
import hbmod  # noqa: E402

RECORD = SRC / "tests" / "golden" / "midi_late.json"
MODS = SRC / "docs" / "modules"
DEPLOY_MS = 0.42                                # fm1-live's deploy per byte (tests/level_test.py)
STEP, PART, T0 = 60, 3000, 4000                 # ms: a note every, each part's length, the first note
PARTS = ("idle", "knobs", "pages")
LOADS = ("notes", "clock", "cc", "all")
SOURCES = ("jack", "USB", "BLE")
NOTES = (48, 55, 60, 64, 67, 72)
HEAR = (50, 57, 64, 71, 53, 60, 67, 74)
BUTTONS = (4, 5, 6, 7, 2, 10)                   # ENV LFO EDIT GLO FX ARP (never SAVE, REC, PLAY, HOME)
SKIP = {"BLUETOOTH", "BIG SCREEN", "PLAY"}      # no synths
END = T0 + len(PARTS) * PART
RUNS = ("alone", "clock", "all")                # heard()'s
METHOD = 5                                      # the way it is measured: older results do not count
FP = [SRC / "firmware" / "src" / x for x in ("input.c", "lcd.c", "platform.c", "usb.c")] + [SRC / "firmware" / "hal" / "fm1_lcd_hw.h"]
FP2 = [SRC / "firmware" / "src" / x for x in ("dock.c", "ble/hx.c", "ble/hx_in.h")]   # (changed by most work on the host:
                                                # measured before it, a warning; for a release (--release) an error)


def touch(knobs, pages, buttons=BUTTONS):
    """the knobs one after another, up and down; then the menu buttons"""
    k = [(t, f"e{2 + i // 20 % 4}:{1 if i % 20 < 10 else -1}") for i, t in enumerate(range(knobs, knobs + PART - 100, 35))]
    for i, t in enumerate(range(pages, pages + PART - 100, 250)):
        k += [(t, f"{buttons[i % len(buttons)]}"), (t + 60, f"{buttons[i % len(buttons)]}^")]
    return k


def script(load):
    """the jack's and the panel's events, USB's, and what each source sent, in order"""
    k, usb, sent = touch(T0 + PART, T0 + 2 * PART), [], {s: [] for s in SOURCES}
    for i in range(len(PARTS) * PART // STEP):
        for s, off, up, ch in (("jack", 0, 0, 0), ("USB", 17, 12, 0), ("BLE", 41, 24, 15)):   # (off half a step later)
            for t, st, v in ((T0 + i * STEP + off, 0x90, 100), (T0 + i * STEP + off + STEP // 2, 0x80, 0)):
                n = NOTES[i % len(NOTES)] + up
                if s == "jack":
                    k.append((t, f"m{st:02x}{n:02x}{v:02x}"))
                else:
                    usb.append((t, f"{st | ch:02x}{n:02x}{v:02x}"))
                sent[s].append((st, n, v))
    if load in ("clock", "all"):                         # 24 a quarter at 120 BPM
        k += [(T0 + 7 + round(i * 125 / 6), "mf8") for i in range(430)]
    if load in ("cc", "all"):
        usb += [(t, f"b04a{40 + abs(i % 80 - 40):02x}") for i, t in enumerate(range(T0 + 7, END, 21))]
    return (",".join(f"{t}:{e}" for t, e in sorted(k, key=lambda x: x[0])),
            ";".join(f"{t}:{m}" for t, m in sorted(usb, key=lambda x: x[0])), sent)


def live(fwsc, keys, ms, flash, ram=None, strict=False, usb=None, wav=None):
    import dock
    env = dict(os.environ, FM1_BENCH_KEYS=keys, FM1_ADC_QUIET="1")
    env.update({k: str(v) for k, v in (("FM1_USB_SEND", usb), ("FM1_DUMPRAM", ram), ("FM1_USB_WAV", wav),
                                       ("FM1_STRICT", "1" if strict else None)) if v})
    with tempfile.TemporaryDirectory() as wd:
        (Path(wd) / "work").mkdir()
        r = subprocess.run([str(dock.live()), "--fwsc", str(fwsc), "--shot", str(ms), "--flash", str(flash),
                            *(["--usb"] if usb or wav else [])], cwd=wd, env=env, capture_output=True, text=True)
    if r.returncode:
        raise RuntimeError((r.stdout + r.stderr)[-400:])


def sym(fwsc, name):
    syms = fwsc.with_suffix(".syms")
    m = re.search(rf"^([0-9a-f]{{8}}) .*\s{name}$", syms.read_text(), re.M) if syms.exists() else None
    if not m:
        raise SystemExit(f"{fwsc}: not a test build: ./build.sh --midi-lat --only --modules none")
    return int(m.group(1), 16) - 0x01C00000


def deployed(fwsc, raw):
    """a flash with the add-on put in, made once for a host and a .dock"""
    import hbdeploy
    kept = SRC / "build" / "midi_late" / (hashlib.sha256(raw + fwsc.read_bytes()).hexdigest()[:24] + ".bin")
    if not kept.exists():
        with tempfile.TemporaryDirectory() as d:
            flash = Path(d) / "flash.bin"
            entries, done = hbdeploy.din_script(raw, 1000)
            live(fwsc, ",".join(entries), int(max(done, 1000 + len(raw) * DEPLOY_MS)) + 4000, flash)
            kept.parent.mkdir(parents=True, exist_ok=True)
            tmp = kept.with_suffix(f".{os.getpid()}")
            shutil.copy(flash, tmp)
            tmp.rename(kept)
    return kept


def trace(ram):
    """a port's own queue (hb_fm1.h hbf_tr): what its app took, and the longest it waited there; None: no such synth"""
    at = [m.start() for m in re.finditer(b"HBFQHTR1", ram[0x30000:0x74000])]
    if not at:
        return None
    if len(at) > 1:
        raise RuntimeError("two hbf_tr in the module's RAM")
    v = struct.unpack_from("<8I", ram, 0x30000 + at[0] + 8)
    return dict(zip(("on", "on_ms", "off", "off_ms", "cc", "merged", "rt", "lost"),
                    (round(x * 256 / 24000, 1) if i in (1, 3) else x for i, x in enumerate(v))))


def waits(fwsc, kept, load):
    """the three parts' waits by source, the draws, and what went wrong"""
    keys, usb, sent = script(load)
    with tempfile.TemporaryDirectory() as d:
        flash, ram = Path(d) / "flash.bin", Path(d) / "ram.bin"
        shutil.copy(kept, flash)
        live(fwsc, keys, END + 400, flash, ram, strict=True, usb=usb)
        b = ram.read_bytes()
    n = struct.unpack_from("<I", b, sym(fwsc, "lat_n"))[0]
    log = [(a >> 16, (a & 0xFFFF) * 16 / 1000, m >> 24, m >> 16 & 255, m >> 8 & 255, m & 255)
           for a, m in struct.iter_unpack("<II", b[sym(fwsc, "lat_log"):][:8 * n])]
    log = [x for x in log if x[0] >= T0 - 100]
    bad = []
    if n >= 2048:
        bad.append("the log is full")
    for i, s in enumerate(SOURCES):
        got = [(st, d1, d2) for _, _, src, st, d1, d2 in log if src == i and st & 0xE0 == 0x80]
        if got != sent[s]:
            bad.append(f"{s}: {len(got)} of {len(sent[s])} notes" if len(got) != len(sent[s]) else f"{s}: out of order")
    tr = trace(b)
    if tr:
        for k, want, what in (("on", 450, "notes"), ("off", 450, "notes' ends"), ("cc", usb.count(":b04a"), "CCs"),
                              ("rt", 430 if load in ("clock", "all") else 0, "clock ticks")):
            if tr[k] + (tr["merged"] if k == "cc" else 0) < want:
                bad.append(f"the synth took {tr[k]} of {want} {what}")
        if tr["lost"]:
            bad.append(f"{tr['lost']} messages lost in the synth's own queue")
    came = 0.0                                  # (its time is in whole ms, so an arrival is known to 1 ms)
    for ms, w, *_ in log:
        if ms - w < came - 1.6:
            bad.append(f"out of order between the inputs at {ms} ms ({came - ms + w:.1f} ms)")
            break
        came = max(came, ms - w)
    r = {"bad": bad, "queue": tr and max(tr["on_ms"], tr["off_ms"]), "clock": max((w for _, w, src, *_ in log if src == 3), default=0.0)}
    for i, p in enumerate(PARTS):               # by when it came: when it was handed over, less its wait
        t0, t1 = T0 + i * PART, T0 + (i + 1) * PART
        r[p] = [[w for ms, w, src, st, *_ in log if src == k and st & 0xE0 == 0x80 and t0 <= ms - w + 1 < t1] for k in range(3)]
    nd = struct.unpack_from("<I", b, sym(fwsc, "lat_dn"))[0]
    dr = [struct.unpack_from("<5H", b, sym(fwsc, "lat_draw") + 10 * i) for i in range(nd)]
    r["draws"] = [[x * 16 / 1000 for x in d[1:]] for d in dr if d[0] >= T0 + PART]
    return r


def heard(fwsc, kept, load):
    """when each note was first heard, ms (None: not found), 12 in each part, found in two ways: by its pitch, and by the first
    sound after a silence. The pitch's strength varies from note to note where the oscillators run free, which looks like
    30 ms of delay; the first sound does not, but a tail or a machine that plays by itself leaves no silence"""
    import numpy as np
    n_part = 12
    ev = [(T0 + 250 * i, HEAR[i % len(HEAR)]) for i in range(len(PARTS) * n_part)]
    end = T0 + 250 * len(ev) + 400
    k = [e for t, n in ev for e in ((t, f"m90{n:02x}64"), (t + 120, f"m80{n:02x}00"))]
    k += touch(T0 + PART, T0 + 2 * PART, [b for b in BUTTONS if b != 10])   # (not ARP: an arpeggio's notes come on its beat)
    k += [(T0 + 7 + round(i * 125 / 6), "mf8") for i in range(430 if load != "alone" else 0)]
    usb = ";".join(f"{t}:b04a40" for t in range(T0 + 7, end, 21)) if load == "all" else None
    with tempfile.TemporaryDirectory() as d:
        flash, wav = Path(d) / "flash.bin", Path(d) / "usb.raw"
        shutil.copy(kept, flash)
        live(fwsc, ",".join(f"{t}:{e}" for t, e in sorted(k, key=lambda x: x[0])), end, flash, strict=True, usb=usb, wav=wav)
        x = np.frombuffer(wav.read_bytes(), "<i2").reshape(-1, 2).astype(float).mean(1)
    at, first = [], []
    for t, n in ev:                             # its pitch (or an octave off): past a quarter of its own peak
        s = x[int(len(x) - (end - t + 40) * 44.1):int(len(x) - (end - t - 240) * 44.1)]
        f, tm = 440 * 2 ** ((n - 69) / 12), np.arange(len(s)) / 44100
        m = max((np.abs(np.convolve(np.exp(-2j * np.pi * g * tm) * s, np.ones(352), "valid"))[::44] for g in (f / 2, f, 2 * f)),
                key=lambda q: q.max() - q[:20].max())
        b, p = m[:20].max(), m.max()
        at.append(int(np.argmax(m > b + .25 * (p - b))) * 44 / 44.1 if p > 1.5 * b and p > 2000 else None)
        a = np.abs(s)
        b, p = a[:1764].max(), a.max()          # (the 40 ms before the note was sent)
        first.append(int(np.argmax(a > .1 * p)) / 44.1 if p > 150 and b < .03 * p else None)
    return at, first


def later(runs):
    """by run: [the worst of idle, knobs, pages], how much later than its earliest in any run a note was heard; how many found"""
    k = len(runs[0][0]) // len(PARTS)           # the first sound, where it is found nearly always; else the pitch
    clear = all(sum(v is not None for v in r[1][i * k:(i + 1) * k]) >= 9 for r in runs for i in range(len(PARTS)))
    runs = [r[clear] for r in runs]
    ev = [HEAR[i % len(HEAR)] for i in range(len(runs[0]))]
    first = {n: min((a for r in runs for a, m in zip(r, ev) if m == n and a is not None), default=0) for n in HEAR}
    k, out = len(ev) // len(PARTS), []
    for r in runs:
        d = [[a - first[n] for a, n in list(zip(r, ev))[i * k:(i + 1) * k] if a is not None] for i in range(len(PARTS))]
        out.append(([round(max(x), 1) if x else None for x in d], [len(x) for x in d]))
    return out


def sha(raw):
    return hashlib.sha256(raw).hexdigest()[:16]


def synths(paths=None):
    out = []
    for p in map(Path, paths or sorted(MODS.glob("*.dock"))):
        raw = p.read_bytes()
        try:
            h = hbmod.parse(raw)[0]
        except (ValueError, struct.error):
            if paths:
                raise SystemExit(f"{p}: not an add-on")
            continue
        if not h["flags"] & (hbmod.HB_F_FX | hbmod.HB_F_PACK | hbmod.HB_F_BLE | hbmod.HB_F_MIRROR | hbmod.HB_F_STAGE) and h["name"] not in SKIP:
            out.append((p, h["name"], raw))
    return out


def fingerprint(files=FP):
    return hashlib.sha256(b"".join(p.read_bytes() for p in files)).hexdigest()[:16]


def series(data, keys, valid):
    return (isinstance(data, dict) and set(data) == set(keys)
            and all(isinstance(row, list) and len(row) == len(PARTS) and all(map(valid, row))
                    for row in data.values()))


def elapsed(x):
    return type(x) in (float, int) and math.isfinite(x) and x >= 0


def judge(e, limit):
    """what is wrong with a result: [(which, how much, in words)]; "hard": lost or swapped notes, never accepted"""
    if e.get("error"):
        return [("hard", 0, e["error"])]
    if e.get("bad"):
        return [("hard", 0, "; ".join(e["bad"]))]
    out = []
    if (e.get("bad") != [] or not series(e.get("wait"), LOADS, elapsed)
            or "queue" not in e or (e["queue"] is not None and not elapsed(e["queue"]))):
        return [("hard", 0, "not all of it was measured")]
    wait = max(max(v) for v in e["wait"].values())
    if wait > limit:
        out.append(("wait", wait, f"notes wait up to {wait:.0f} ms"))
    if e["queue"] is not None and e["queue"] > limit:
        out.append(("queue", e["queue"], f"it keeps notes up to {e['queue']:.0f} ms in its own queue: what is taken only by its loop, and the notes behind it?"))
    # Adapter dequeue proves neither DSP consumption nor audible onset.
    found, heard = e.get("found"), e.get("heard")
    if found is None and heard is None:
        out.append(("unheard", 0, "audio was not measured"))
    elif (not series(found, RUNS, lambda v: type(v) is int and 0 <= v <= 12)
          or not series(heard, RUNS, lambda v: v is None or elapsed(v))
          or any((n == 0) != (delay is None) for r in RUNS for n, delay in zip(found[r], heard[r]))):
        return [("hard", 0, "incomplete or inconsistent phase measurements")]
    elif min(map(min, found.values())) < 9:
        out.append(("unheard", 0, "too few notes detected in at least one phase"))
    else:
        adds = max(b - a for r in RUNS[1:] for a, b in zip(heard["alone"], heard[r]))
        if adds > limit:
            out.append(("adds", round(adds, 1), f"clock or CCs increase the worst onset by {adds:.0f} ms"))
    return out


WAIT_CAP = 30.0         # ms: what no reason excuses. (Every synth on the page was within it on 2027-01-01, all but one within the limit)


def allowed(e, wrong):
    """accepted, for this very .dock, and no worse than it was then"""
    a = e.get("accepted")
    if any(w in ("wait", "queue") and v > WAIT_CAP for w, v, _ in wrong):
        return False
    return (bool(a) and a["sha"] == e["sha"] and bool(a.get("why", "").strip())
            and all(w != "hard" and w in a["worst"] and v <= a["worst"][w] * 1.1 + 5
                    for w, v, _ in wrong))


def report(level, name, text):
    """a line for people, and one GitHub shows on the pull request"""
    print(f"{level.upper():<8}{name}: {text}")
    if os.environ.get("GITHUB_ACTIONS"):
        print(f"::{level} title=MIDI timing: {name}::{text}")


def check(limit, heard_limit, release=False):
    rec = json.loads(RECORD.read_text()) if RECORD.exists() else {}
    fails = warns = 0
    all_, fp, fp2 = synths(), fingerprint(), fingerprint(FP2)
    if not all_:
        raise SystemExit("no synths in docs/modules")
    for p, name, raw in all_:
        e = rec.get(p.stem)
        again = f"./build.sh --midi-lat --only --modules none && tests/midi_late_test.py --record {p.relative_to(SRC)}"
        if not e or e["sha"] != sha(raw) or e.get("method") != METHOD:
            fails += 1
            report("error", name, f"{'never' if not e else 'not'} measured{'' if not e else ' as it is now'} for late notes while the screen draws. Run: {again}")
            continue
        wrong = judge(e, limit)
        if wrong:
            ok = allowed(e, wrong)
            fails, warns = fails + (not ok), warns + ok
            report("warning" if ok else "error", name, "; ".join(t for _, _, t in wrong)
                   + (f" (accepted: {e['accepted']['why']})" if ok else f", more than any reason excuses ({WAIT_CAP:.0f} ms)" if any(w in ("wait", "queue") and v > WAIT_CAP for w, v, _ in wrong) else
                      ", worse than what was accepted" if e.get("accepted") and wrong[0][0] != "hard" else ""))
        elif e["fp"] != fp:                     # (what is late anyway stays so)
            fails += 1
            report("error", name, f"on time, but measured before the host's MIDI or screen code changed. Run: {again}")
        elif e.get("fp2") != fp2:
            fails, warns = fails + release, warns + (not release)
            report("error" if release else "warning", name, f"on time, but measured before dock.c or the radio's code changed. Before a release: {again}")
        elif (heard_ := max(map(max, e["heard"].values()))) > heard_limit:
            warns += 1
            report("warning", name, f"taken in time, but one was heard {heard_:.0f} ms late: a slow attack, a knob that changes it, or does it wait elsewhere?")
    print(f"{len(all_)} synths: {len(all_) - fails - warns} on time, {warns} warnings, {fails} errors")
    return fails


def selftest():
    """what must not pass: each once got through, or could"""
    good = {"sha": "a", "method": METHOD, "fp": "f", "bad": [], "queue": 2.0, "wait": {x: [1, 1, 1] for x in LOADS},
            "heard": {r: [5, 5, 5] for r in RUNS}, "found": {r: [12, 12, 12] for r in RUNS}}
    blind = dict(good, queue=None)
    late = dict(good, wait=dict(good["wait"], all=[1, 25, 1]))
    acc = {"sha": "a", "worst": {"wait": 25}, "why": "x"}
    cases = [
        (dict(good, heard=dict(good["heard"], all=[5, 155, 5])), False, "fast queue but late sound"),
        (dict(good, heard={r: [None]*3 for r in RUNS}, found={r: [0]*3 for r in RUNS}), False, "fast queue but silent"),
        (dict(good, wait={x: [1] for x in LOADS}), False, "missing knob and page measurements"),
        (dict(good, queue=float("nan")), False, "invalid queue measurement"),
        (dict(good, found={"alone": [12]*3}), False, "missing audio coverage"),
        (dict(good, bad=["lost"], accepted=dict(acc, worst={"hard": 0})), False, "hard failure cannot be waived"),
        (dict(late, accepted=dict(acc, why="   ")), False, "blank exception"),
        (good, True, "on time"), (blind, True, "no queue to look into, but heard on time"),
        (late, False, "late in the host"), (dict(late, accepted=acc), True, "... accepted"),
        (dict(late, accepted=dict(acc, sha="b")), False, "... accepted for another file"),
        (dict(late, accepted=dict(acc, worst={"wait": 10})), False, "... worse than accepted"),
        (dict(good, wait=dict(good["wait"], all=[1, 90, 1]), accepted=dict(acc, worst={"wait": 90})), False, "90 ms late, whatever the reason"),
        (dict(good, queue=231.0), False, "kept in its own queue"),
        (dict(good, queue=231.0, accepted=acc), False, "... with only the host's wait accepted"),
        (dict(blind, heard=dict(good["heard"], all=[5, 155, 5])), False, "heard 150 ms later with CCs"),
        (dict(blind, heard=dict(good["heard"], all=[5, 155, 5]), accepted=acc), False, "... with only the host's wait accepted"),
        (dict(blind, found={r: [0, 0, 0] for r in RUNS}), False, "no note found"),
        ({k: v for k, v in blind.items() if k != "heard" and k != "found"}, False, "the sound not measured"),
        (dict(good, wait={"notes": [1, 1, 1]}), False, "CCs and clock not measured"),
        (dict(late, bad=["x"], accepted=acc), False, "lost notes, accepted"),
    ]
    fails = 0
    for e, want, what in cases:
        wrong = judge(e, 8.0)
        got = not wrong or allowed(e, wrong)
        fails += got != want
        print(f"  {'ok  ' if got == want else 'FAIL'}  {what}: {'passes' if got else 'does not pass'}")
    return fails


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("docks", nargs="*")
    ap.add_argument("--fwsc", type=Path, default=SRC / "build" / "fm1-dock-midilat.fwsc")
    ap.add_argument("--limit", type=float, default=8.0, help="ms a note may wait in the host (default 8: a sound block is 5.8)")
    ap.add_argument("--heard", type=float, default=20.0, help="ms later than its earliest a note may be heard (default 20)")
    ap.add_argument("--jobs", type=int, default=max(2, (os.cpu_count() or 4) - 2))
    ap.add_argument("--no-heard", action="store_true", help="only the waits (no numpy needed); not for --record")
    ap.add_argument("--json", type=Path, help="all the waits, to FILE")
    ap.add_argument("--record", action="store_true")
    ap.add_argument("--accept", metavar="WHY")
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--release", action="store_true", help="with --check: what was measured with another dock.c is an error")
    ap.add_argument("--selftest", action="store_true", help="the rules of --check, on made-up results")
    a = ap.parse_args()
    if a.selftest:
        sys.exit(bool(selftest()))
    if a.check:
        sys.exit(bool(check(a.limit, a.heard, a.release)))
    if a.accept is not None and not a.accept.strip():
        ap.error("--accept needs a nonempty reason")
    if a.no_heard and (a.record or a.accept):
        ap.error("--record needs all of it")
    a.fwsc = a.fwsc.resolve()
    sym(a.fwsc, "lat_n")
    docks, raws, bad = synths(a.docks), {}, []
    rec = json.loads(RECORD.read_text()) if RECORD.exists() else {}
    print("the longest a note waited, ms: idle / knobs / pages" + " " * 28 + "| in its own queue | draws: longest, the LCD's share, longest without a wait for it | heard late: alone, clock, all")
    print(f"{'':<12}" + "".join(f"{x:>21}" for x in LOADS) + "  clock")

    def run(first, x):                          # (once the add-on is put in; all runs side by side)
        return heard(a.fwsc, first.result(), x[1]) if x[0] == "heard" else waits(a.fwsc, first.result(), x)

    def one(job):
        try:
            w = {x: f.result() for x, f in job.items()}
            return {x: w[x] for x in LOADS}, later([w["heard", r] for r in RUNS]) if ("heard", RUNS[0]) in w else None
        except (RuntimeError, struct.error, OSError) as e:
            return str(e)[-300:], None
    with ThreadPoolExecutor(a.jobs) as ex, ThreadPoolExecutor(a.jobs) as put:
        jobs = []
        for p, name, raw in docks:
            first = put.submit(deployed, a.fwsc, raw)
            jobs.append({x: ex.submit(run, first, x) for x in (*LOADS, *(() if a.no_heard else (("heard", r) for r in RUNS)))})
        for (p, name, raw), job in zip(docks, jobs):
            w, h = one(job)
            e = {"name": name, "sha": sha(raw), "method": METHOD, "fp": fingerprint(), "fp2": fingerprint(FP2)}
            if isinstance(w, str):
                e["error"] = w
            else:
                raws[p.stem] = w
                e["bad"] = [f"{x}: {b}" for x in LOADS for b in w[x]["bad"]]
                e["wait"] = {x: [round(max((v for s in w[x][q] for v in s), default=0), 1) for q in PARTS] for x in LOADS}
                e["clock"] = round(max(w[x]["clock"] for x in ("clock", "all")), 1)
                q = [w[x]["queue"] for x in LOADS]
                if None in q and any(x is not None for x in q):
                    e["bad"].append("adapter trace missing for some loads")
                e["queue"] = None if None in q else max(q)
                if h:
                    e["heard"] = {r: x[0] for r, x in zip(RUNS, h)}
                    e["found"] = {r: x[1] for r, x in zip(RUNS, h)}
            wrong = judge(e, a.limit)
            if a.no_heard:
                wrong = [x for x in wrong if x[0] != "unheard"]
            old = rec.get(p.stem, {}).get("accepted")
            if wrong and wrong[0][0] != "hard":
                if a.accept:
                    e["accepted"] = {"sha": e["sha"], "worst": {k: v for k, v, _ in wrong}, "why": a.accept}
                elif old and old.get("sha") == e["sha"]:   # (that .dock's only)
                    e["accepted"] = old
            ok, why = not wrong, "; ".join(t for _, _, t in wrong)
            rec[p.stem] = e
            if not ok:
                bad.append(name)
            if "wait" not in e:
                print(f"{name:<12} ERROR {why}", flush=True)
                continue
            dr = [x for l in LOADS for x in w[l]["draws"]]
            tot = sum(x[0] for x in dr)
            print(f"{name:<12}" + "".join("  " + "/".join(f"{v:5.1f}" for v in e["wait"][x]) + "  " for x in LOADS) + f"{e['clock']:7.1f}"
                  + (" |    - " if e["queue"] is None else f" | {e['queue']:5.1f}")
                  + f" | {max((x[0] for x in dr), default=0):6.1f} {100 * sum(x[1] for x in dr) / tot if tot else 0:3.0f}% {max((x[2] for x in dr), default=0):5.1f} | "
                  + ("" if not h else "  ".join("/".join("-" if v is None else f"{v:.0f}" for v in x) + f" ({sum(n)} of 36)" for x, n in h))
                  + ("" if ok else f"  LATE: {why}"), flush=True)
    if a.record or a.accept:
        RECORD.write_text("{\n" + ",\n".join(f"{json.dumps(k)}: {json.dumps(rec[k])}" for k in sorted(rec)) + "\n}\n")
    if a.json:
        a.json.write_text(json.dumps(raws))
    print(f"{len(docks) - len(bad)} of {len(docks)} on time (limit {a.limit} ms)")
    sys.exit(bool(bad))


if __name__ == "__main__":
    main()
