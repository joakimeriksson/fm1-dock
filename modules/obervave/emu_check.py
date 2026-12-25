#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""OBERVAVE in fm1-emu: each scenario plays the panel or MIDI (fm1-live's key script) and checks what the audio and the
host's log say.
    uv run --with numpy --with scipy --with Pillow modules/obervave/emu_check.py [NAME ...]
        (build/fm1-dock_xip.bin with OBERVAVE in the package: ./build.sh, or ./build.sh --only)
Scenarios: play (it starts, a chord on the keys sounds, not clipped), heavy (8 voices, the 24 dB filter, both
oscillators saw + pulse, noise, chorus, delay and reverb on: the render's worst block and its overruns, on two cores
and on one), save (MEMORY's SAVE SAVE and OCT+ with a note still sounding, then straight to the module list: both
are kept, as #152 asks; a restart from the same flash plays the dark sound an octave up). Ids: buttons OCT+ 1, SEL 3,
HOME 8, SAVE 9; encoders e6 PRESETS; key k is 14 + k."""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from scipy.io import wavfile

ROOT = Path(__file__).resolve().parents[2]
SR = 44100
BIN = ROOT / "build" / "fm1-dock_xip.bin"


def slot_index(name):
    """the picker's place of `name` (the built-in sine first), from the image's slot table"""
    sys.path.insert(0, str(ROOT / "tools"))
    import hbmod
    import struct
    img = BIN.read_bytes()
    names = []
    for i in range(32):
        magic, at, size, _ = struct.unpack_from("<IIII", img, 0x14000 + 16 * i)
        if magic != 0x544F4C53:
            break
        names.append(hbmod.parse(img[at - 0x02000000:at - 0x02000000 + size])[0]["name"])
    return 1 + names.index(name)


def pick():
    return f"700:8,750:8^,900:e6:{slot_index('OBERVAVE')},1100:8,1150:8^"


def run(keys, ms, wd, flash=None, extra=()):
    cmd = [sys.executable, str(ROOT / "tools/dock.py"), "emu", "--bin", str(BIN), "--ms", str(ms), "--keys", keys,
           "--out", str(wd)] + (["--flash", str(flash)] if flash else []) + list(extra)
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        raise SystemExit(r.stdout + r.stderr)
    sr, d = wavfile.read(Path(wd) / "audio.wav")
    return d.astype(np.float64) / 32768, (Path(wd) / "log.txt").read_text()


def seg(x, a, b):
    return x[int(a * SR):int(b * SR)].mean(axis=1)


def rms_db(x, a, b):
    return 10 * np.log10(np.mean(seg(x, a, b) ** 2) + 1e-12)


def centroid(x, a, b):
    s = seg(x, a, b)
    S = np.abs(np.fft.rfft(s * np.hanning(len(s))))
    f = np.fft.rfftfreq(len(s), 1 / SR)
    return float((S * f).sum() / S.sum())


def pitch(x, a, b):
    """the fundamental: the autocorrelation's first peak past its first dip (a saw's harmonics do not fool it)"""
    s = seg(x, a, b)
    s = s - s.mean()
    ac = np.correlate(s, s, "full")[len(s) - 1:]
    lo = int(np.argmax(ac < 0))
    lag = lo + int(np.argmax(ac[lo:SR // 40]))
    return SR / lag


def render(log):
    m = re.search(r"worst \d+ \(([\d.]+) %\), (\d+) overruns", log)
    return (float(m.group(1)), int(m.group(2))) if m else (999.0, -1)


def check(name, ok, msg):
    print(f"{'PASS' if ok else 'FAIL'}  {name:6} {msg}")
    return ok


def s_play(wd):
    keys = pick() + ",4000:mb03d00" + "".join(f",5000:{k},7000:{k}^" for k in (14, 18, 21, 25, 28, 32))   # (ARP off)
    x, log = run(keys, 8500, wd)
    peak = np.abs(x[int(5.0 * SR):int(7.0 * SR)]).max()
    w, over = render(log)
    return check("play", "obervave: OberVave 4.0" in log and rms_db(x, 5.3, 6.8) > -40 and peak < 0.999 and over == 0,
                 f"started; a six-key chord {rms_db(x, 5.3, 6.8):.1f} dB, peak {peak:.3f}; render worst {w:.1f} %, "
                 f"{over} overruns")


# CCs (OberVave's map, obv_params.h: fixed ones, the rest from 20 up): MODE POLY, ARP off (program 1, DARK ARP, has it
# on), TYPE LP24, OSC 1 and 2 saw + pulse, NOISE, CUTOFF open, RESO, DRIVE, chorus, delay and reverb MIX full (track A
# sends to all three)
HEAVY_CC = ["3600", "3d00", "2266", "147f", "187f", "1728", "4a7f", "4730", "2340", "457f", "4d7f", "517f"]
CHORD8 = ["30", "3c", "43", "48", "4c", "4f", "53", "58"]


def s_heavy(wd):
    keys = pick() + "".join(f",4000:mb0{c}" for c in HEAVY_CC)
    keys += "".join(f",4500:m90{n}7f,8500:m80{n}00" for n in CHORD8)
    x2, log2 = run(keys, 10500, wd)
    w2, o2 = render(log2)
    c1 = re.search(r"second core: ([^;]+);", log2)
    x1, log1 = run(keys, 10500, Path(wd) / "one", extra=("--flaky-core1", "0.00001", "--seed", "1"))
    w1, o1 = render(log1)
    one = "1 core" in log1 or "held" in log1
    return check("heavy", w2 <= 90 and o2 == 0 and rms_db(x2, 5.0, 8.0) > -40,
                 f"8 voices LP24, 2 oscs, noise, drive, chorus + delay + reverb: worst block {w2:.1f} % with "
                 f"{c1.group(1) if c1 else '?'}, {o2} overruns; on one core{'' if one else ' (?)'} {w1:.1f} %, {o1} "
                 f"overruns; level {rms_db(x2, 5.0, 8.0):.1f} / {rms_db(x1, 5.0, 8.0):.1f} dB")


def s_save(wd):
    wd = Path(wd)
    flash = wd / "flash.bin"
    if flash.exists():
        flash.unlink()
    play = f"700:8,750:8^,900:e6:{slot_index('OBERVAVE')},1100:8,1150:8^,5000:21,6000:21^"   # (from the sine: last played)
    xr, _ = run(play, 6500, wd / "ref")
    # CUTOFF 15 (CC 74) on track A's sound, OCT+, a MIDI note held; SAVE, SAVE (MEMORY: slot 1); then HOME held, the
    # list, the sine (SEL): OberVave switched away with the note still sounding, its save not written yet
    a = pick() + ",4000:mb04a0f,4200:1,4250:1^,4400:m90307f,4600:9,4650:9^,5000:9,5050:9^"
    a += f",5300:8,6900:8^,7100:e6:-{slot_index('OBERVAVE')},7300:3,7350:3^"
    _, log1 = run(a, 11000, wd / "a", flash)   # (on to the host's next store save: the sine is what played last)
    x, log2 = run(play, 6500, wd / "b", flash)
    pr, p = pitch(xr, 5.2, 5.9), pitch(x, 5.2, 5.9)
    cr, c = centroid(xr, 5.2, 5.9), centroid(x, 5.2, 5.9)
    banks = len(re.findall(r"bank saved", log1))
    lr, l = rms_db(xr, 5.2, 5.9), rms_db(x, 5.2, 5.9)
    # (CUTOFF 15 under the 24 dB filter: far quieter, as dark as the unsaved sound an octave lower, though the filter
    # tracks the key)
    return check("save", banks >= 1 and 1.7 < p / pr < 2.3 and l < lr - 6 and l > -60,
                 f"{banks} bank(s) saved at the switch; after a restart the key plays {p:.0f} Hz (unsaved {pr:.0f}: "
                 f"OCT+ kept), {l:.1f} dB, brightness {c:.0f} Hz (unsaved {lr:.1f} dB, {cr:.0f} Hz: CUTOFF 15 kept)")


SCEN = {"play": s_play, "heavy": s_heavy, "save": s_save}


def main():
    names = sys.argv[1:] or list(SCEN)
    ok = True
    with tempfile.TemporaryDirectory() as t:
        for n in names:
            d = Path(t) / n
            d.mkdir()
            ok &= SCEN[n](d)
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
