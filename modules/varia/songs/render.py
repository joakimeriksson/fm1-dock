#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""VARIA's songs as audio, from fm1-dock's emulator running the unit's firmware with VARIA (build/fm1-dock.fwsc):
the public set in the banks (sent as send.py sends it), the song's .hbk written into VARIA's song banks (as
tools/dock.py bank-put), the TRACKER page (FX x8), the song view (GLO), PLAY: the song from the top, and 3 s after.

    modules/varia/songs/render.py OUT_DIR [SONG ...]      SONG: a name in songs/ (default: every .hbk there)
OUT_DIR/NAME.wav as the unit plays it (its level, unchanged), and with --mp3 docs/varia/audio/NAME.mp3: normalised to
-1 dBTP (the peak, 4x oversampled), 128 kbit/s (lame). It prints each song's level and peak, and the samples at full
scale (clipped). Needs numpy, scipy, fm1-live (FM1_LIVE), and lame for --mp3."""
import argparse
import subprocess
import sys
from pathlib import Path

import numpy as np
from scipy.io import wavfile
from scipy.signal import resample_poly

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(HERE.parent))
sys.path.insert(0, str(ROOT / "tools"))
import emu_check as E  # noqa: E402
import midi2hbk  # noqa: E402

SET = HERE.parent / "sets/varia-public-64.vaz"


def seconds(mid):
    div, bpm, ev = midi2hbk.read_midi(mid)
    bars = -(-max(e[0] for e in ev) // (4 * div))
    return bars * 4 * 60.0 / bpm


def render(name, out, flash):
    hbk, mid = HERE / f"{name}.hbk", HERE / f"{name}.mid"
    wd = out / f"work-{name}"
    wd.mkdir(parents=True, exist_ok=True)
    f = wd / "flash.bin"
    f.write_bytes(flash.read_bytes())
    put, t = E.bank_put(hbk, 3000)
    t0 = int(t) + 3000
    keys = put + [f"{t0 + int(e.split(':')[0])}" + e[e.index(":"):] for e in E.FX8]
    play = t0 + 2800
    keys += [f"{t0 + 2500}:7", f"{play}:12"]
    E.run(keys, play + int(seconds(mid) * 1000) + 4000, wd, f)
    sr, d = wavfile.read(wd / "audio.wav")
    loud = np.flatnonzero(np.abs(d).max(axis=1) > 8)
    a = loud[loud > int((play - 500) / 1000 * sr)][0] if len(loud) else 0
    d = d[max(0, a - sr // 20):]
    wavfile.write(out / f"{name}.wav", sr, d)
    x = d.astype(np.float64) / 32768
    return x, int((np.abs(d) >= 32767).sum())


def mp3(name, x, out):
    tp = np.abs(resample_poly(x, 4, 1, axis=0)).max()
    g = 10 ** (-1 / 20) / tp
    y = np.clip(x * g, -1, 1)
    w = out / f"{name}-norm.wav"
    wavfile.write(w, 44100, (y * 32767).astype(np.int16))
    dst = ROOT / "docs/varia/audio" / f"{name}.mp3"
    subprocess.run(["lame", "--quiet", "-b", "128", "--tt", name, str(w), str(dst)], check=True)
    return dst, 20 * np.log10(g)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("out")
    ap.add_argument("songs", nargs="*")
    ap.add_argument("--mp3", action="store_true")
    a = ap.parse_args()
    out = Path(a.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    flash = E.mfx_flash(out, SET)
    for name in a.songs or sorted(p.stem for p in HERE.glob("*.hbk")):
        x, clipped = render(name, out, flash)
        rms = 10 * np.log10(np.mean(x ** 2) + 1e-12)
        line = f"{name:16} {len(x) / 44100:6.1f} s  RMS {rms:6.1f} dBFS  peak {20 * np.log10(np.abs(x).max() + 1e-12):6.1f} dBFS  clipped {clipped}"
        if a.mp3:
            dst, g = mp3(name, x, out)
            line += f"  -> {dst.relative_to(ROOT)} ({g:+.1f} dB)"
        print(line, flush=True)


if __name__ == "__main__":
    main()
