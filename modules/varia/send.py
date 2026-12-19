#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""VARIA's patches to the module playing: one patch (.vap), a pack (.vaz), or a folder of .vap as one pack.

  modules/varia/send.py FILE.vap                   to an FM-1 running fm1-dock with VARIA (tools/dock.py send; USB-MIDI,
                                                    python-rtmidi: uv run --with python-rtmidi modules/varia/send.py ...)
  modules/varia/send.py FILE.vap --emu [--fwsc build/fm1-dock.fwsc] [--note 60] [--vel 100] [--hold 2] [--ms 9000]
                                                    in fm1-emu instead: fm1-dock boots, VARIA is picked, the patch goes
                                                    in through the DIN jack (MODULE frames), the note plays
                                                    (tools/dock.py emu: build/emu-varia-send/audio.wav, screen, log)
  modules/varia/send.py DIR [--emu ...]            the .vap files in DIR (VAP1, VAP2 or VAP3), as one pack (up to 64)
  modules/varia/send.py FILE.vaz [--emu ...]       a pack already made (sets/varia-public-64.vaz)
A single patch is added after the set; a pack replaces the set. What is sent is also written to build/varia/."""
import argparse
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE / "tools"))
sys.path.insert(0, str(ROOT / "tools"))
import vapz  # noqa: E402

# fm1-live's key script: hold HOME for the picker, move to VARIA (the dock's first slot, after its sine), load it
PICK = ["600:8", "2300:8^", "2700:e0:1", "3000:12", "3100:12^"]


def emu_frames(blob, t0):
    """tools/dock.py send's MODULE frames (hbdeploy.send_file) as fm1-live MIDI entries, paced by the jack's byte time"""
    import struct
    import hbdeploy as hd
    steps = [b"B" + struct.pack("<II", len(blob), 0)]
    steps += [b"D" + struct.pack("<I", at) + blob[at:at + hd.CHUNK] for at in range(0, len(blob), hd.CHUNK)]
    steps.append(b"E")
    out, t = [], t0
    for i, st in enumerate(steps):
        f = hd.frame(hd.MODULE, i, st)
        out.append(f"{int(t)}:m{f.hex()}")
        t += len(f) * hd.BYTE_MS + 20
    return out, t


def out_set(loc):
    return "out" in loc and loc["out"] is not None


def main():
    out = None
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("file", help="a .vap, a .vaz or a folder of .vap")
    ap.add_argument("--emu", action="store_true")
    ap.add_argument("--fwsc", default=str(ROOT / "build/fm1-dock.fwsc"))
    ap.add_argument("--note", type=int, default=60)
    ap.add_argument("--vel", type=int, default=100)
    ap.add_argument("--hold", type=float, default=2.0)
    ap.add_argument("--ms", type=int, default=9000)
    ap.add_argument("--port")
    ap.add_argument("--flash", help="--emu: the flash chip in this file (kept for the next run)")
    ap.add_argument("--no-note", action="store_true", help="--emu: send only")
    a = ap.parse_args()
    if Path(a.file).is_dir():
        vaps = [p.read_bytes() for p in sorted(Path(a.file).glob("*.vap"))]
        if not vaps or len(vaps) > 64:
            raise SystemExit(f"{len(vaps)} patches: a pack holds 1 to 64")
        blob = vapz.pack(vaps)
        name = f"{Path(a.file).stem} ({len(vaps)} patches)"
        out = ROOT / "build/varia" / (re.sub(r"[^\w.-]+", "_", Path(a.file).stem) + ".vaz")
    elif a.file.endswith(".vaz"):                                       # a pack already made (sets/*.vaz)
        blob = Path(a.file).read_bytes()
        if blob[:4] != b"VAZP":
            raise SystemExit(f"{a.file}: not a VAZP pack")
        name = f"{Path(a.file).stem} (a pack)"
        out = ROOT / "build/varia" / Path(a.file).name
    elif a.file.endswith(".vap"):
        blob = Path(a.file).read_bytes()
        if blob[:4] not in (b"VAP1", b"VAP2", b"VAP3"):
            raise SystemExit(f"{a.file}: not a VARIA patch")
        name = blob[4:20].decode("ascii", "replace").strip()
    else:
        raise SystemExit(f"{a.file}: a .vap, a .vaz or a folder of .vap")
    if not out_set(locals()):
        out = ROOT / "build/varia" / (re.sub(r"[^\w.-]+", "_", name.strip()) + ".vap")
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(blob)
    print(f"{out}: {len(blob)} bytes ({name})")
    if not a.emu:
        cmd = [sys.executable, str(ROOT / "tools/dock.py"), "send", str(out)] + (["--port", a.port] if a.port else [])
        sys.exit(subprocess.run(cmd).returncode)
    frames, t = emu_frames(blob, 4000)
    t_on = int(t + 1500)
    if a.no_note:
        keys = PICK + frames
        cmd = [sys.executable, str(ROOT / "tools/dock.py"), "emu", "--fwsc", a.fwsc, "--ms", str(max(a.ms, int(t + 3000))),
               "--keys", ",".join(keys), "--out", str(ROOT / "build/emu-varia-send")] + (["--flash", a.flash] if a.flash else [])
        sys.exit(subprocess.run(cmd).returncode)
    st = f"{0x90:02x}{a.note:02x}{a.vel:02x}"
    keys = PICK + frames + [f"{t_on}:m{st}", f"{int(t_on + a.hold * 1000)}:m80{a.note:02x}00"]
    print(f"note {a.note} at {t_on} ms, velocity {a.vel}, held {a.hold} s")
    cmd = [sys.executable, str(ROOT / "tools/dock.py"), "emu", "--fwsc", a.fwsc, "--ms", str(a.ms),
           "--keys", ",".join(keys), "--out", str(ROOT / "build/emu-varia-send")] + (["--flash", a.flash] if a.flash else [])
    sys.exit(subprocess.run(cmd).returncode)


if __name__ == "__main__":
    main()
