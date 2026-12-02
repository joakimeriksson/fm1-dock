#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Every synth's keys and the input path (docs/INPUT-PLAN.md 4, 10), in fm1-live on the FM-1 build: does TRANSPOSE
reach the synth's keys (it plays key 0 at +3 as it plays key 3 at 0, and key 9 at -5 as key 4), and does it give
the host its play entry (PLAY's arpeggio and sequence can play it)?

    FM1_LIVE=<fm1-live with FM1_ADC_QUIET> python3 tests/ask_test.py [NAME...] [--extra DOCK]

The audio is compared where the key sounds, the best of +-3 ms apart (the main loop's timing moves with the screen
drawn): err is the difference's energy over the signal's, 0 the same. A synth whose transposed key does not match
(and differs from the untransposed one) is wrong; one whose transposed key is the untransposed one does not ask
(RAW, or not moved yet)."""
import argparse
import re
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import golden  # noqa: E402

O_TR = 9                                        # dock.c: TRANSPOSE's OPTIONS line, past the list's synths
RAW = {"AMB-1", "DUB-1", "FOMNI", "NIAGARA", "MINIPOPS"}   # keys that are not pitches (INPUT-PLAN 7.1)
NOTES = {"SINE", "EMINENT", "ENSEMBLE", "KEYS", "FM6", "PROPHET", "FMINI-1", "BAND"}   # the host plays their keys
T_KEY, KEY_MS = 5200, 600


def script(b, how, n_mods, tr, key):
    """TRANSPOSE set to tr (its line turned, 0: turned by nothing), then `key` (0 = F3) held KEY_MS ms"""
    out = []
    if isinstance(how, golden.Path):            # (a deployed synth plays from power-on, the list's last: HOME held)
        out += ["700:8", "2300:8^", f"2600:e6:{O_TR + 1}", f"3000:e1:{tr:+d}", "3400:8", "3450:8^"]
    else:                                       # (the sine: a short HOME, TRANSPOSE; then the synth, the list's line how)
        out += ["700:8", "750:8^", f"900:e6:{n_mods + O_TR}", f"1300:e1:{tr:+d}"]
        if how:
            out += [f"1700:e6:{how - n_mods - O_TR}"]
        out += ["2600:8", "2650:8^"]
    return ",".join(out + [f"{T_KEY}:{14 + key}", f"{T_KEY + KEY_MS}:{14 + key}^"])


def left(pcm):
    s = struct.unpack(f"<{len(pcm) // 2}h", pcm)
    return s[0::4]                              # (the left channel, every other frame: 22 kHz)


def err(a, b, t0, t1, rate=22050):
    """the difference's energy over a's, at the best shift within +-3 ms"""
    i0, i1, best = int(t0 * rate), int(t1 * rate), None
    x = a[i0:i1]
    ex = sum(v * v for v in x) or 1
    for sh in range(-66, 67, 2):
        y = b[i0 + sh:i1 + sh]
        if len(y) != len(x):
            continue
        e = sum((p - q) * (p - q) for p, q in zip(x, y)) / ex
        best = e if best is None or e < best else best
    return best if best is not None else 9.9


def onset(a, rate=22050):
    """when the audio first moves after the key (s, in the USB audio's own time)"""
    for i, v in enumerate(a):
        if abs(v) > 64:
            return i / rate
    return 0.0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("names", nargs="*")
    ap.add_argument("--extra", action="append", default=[])
    ap.add_argument("-j", type=int, default=4)
    a = ap.parse_args()
    b = golden.Board("fm1")
    syms = (golden.SRC / "build" / "fm1-dock.syms").read_text()
    m = re.search(r"^([0-9a-f]{8}) .*\smod_play$", syms, re.M)
    mod_play = int(m.group(1), 16) - 0x01C00000 if m else None
    synths = b.synths(a.extra)
    names = [n for n in synths if not a.names or n in a.names]
    n_mods_base = 1 + len(b.builtins())

    def one(name):
        b = golden.Board("fm1")                 # (its own: live() keeps the run's RAM in it)
        how = synths[name]
        n_mods = n_mods_base + (1 if isinstance(how, golden.Path) else 0)
        flash = b.flash_for(how) if isinstance(how, golden.Path) else None
        runs, played = {}, {}
        for case, tr, key in (("p3", 3, 0), ("r3", 0, 3), ("m5", -5, 9), ("r4", 0, 4), ("u0", 0, 0)):
            import shutil
            import tempfile
            f = None
            if flash:
                f = Path(tempfile.mkdtemp()) / "flash.bin"
                shutil.copy(flash, f)
            keys = script(b, how, n_mods, tr, key)
            if name in b.prelude:
                keys = b.prelude[name] + "," + keys
            pcm, mo, log = b.live(T_KEY + KEY_MS + 800, keys, f)
            runs[case] = left(pcm)
            played[case] = [d1 for t, st, d1, d2 in mo if st & 0xF0 == 0x90 and d2 and t >= T_KEY - 5]
            if case == "p3" and mod_play is not None and len(b.last_ram) > mod_play + 4:
                played["entry"] = struct.unpack_from("<I", b.last_ram, mod_play)[0] != 0
        # (the key's window in the audio: from the untransposed run's onset after the key, ~0.5 s)
        t0 = max(0.0, (T_KEY - 300) / 1000)
        t0 = onset(runs["u0"][int(t0 * 22050):]) + t0
        t1 = t0 + 0.45
        e_p3, e_m5 = err(runs["p3"], runs["r3"], t0, t1), err(runs["m5"], runs["r4"], t0, t1)
        e_raw = err(runs["p3"], runs["u0"], t0, t1)
        midi_ok = played["p3"] == played["r3"] and played["m5"] == played["r4"]
        return name, e_p3, e_m5, e_raw, midi_ok, played

    from concurrent.futures import ThreadPoolExecutor
    bad = []
    with ThreadPoolExecutor(a.j) as ex:
        for name, e_p3, e_m5, e_raw, midi_ok, played in ex.map(one, names):
            asks = e_p3 < 0.05 and e_m5 < 0.05 and midi_ok
            entry = played.get("entry")
            kind = "RAW" if name in RAW else "NOTES" if name in NOTES else "ASK"
            if kind == "RAW":
                ok = e_raw < 0.05
                say = "keys stay (RAW)" if ok else "RAW, but its keys moved?"
            elif kind == "NOTES":
                ok = asks
                say = "the host plays it: transposed" if ok else "NOT transposed"
            else:
                ok = asks and entry
                say = ("asks, play entry" if ok else "asks, NO play entry" if asks else
                       "does not ask (keys as before)" if e_raw < 0.05 else "transposed key differs")
            print(f"  {'ok  ' if ok else 'FAIL'} {name:12s} {say:32s} err +3 {e_p3:.3f}, -5 {e_m5:.3f}, "
                  f"untransposed {e_raw:.3f}; MIDI {'same' if midi_ok else played}")
            if not ok:
                bad.append(name)
    print("all as they should" if not bad else f"{len(bad)}: {', '.join(bad)}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
