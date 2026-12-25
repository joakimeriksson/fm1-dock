#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""OBERVAVE's SMK-37 interface (#127) in fm1-emu (fm1-live, headless), the package of an SMK-37 build:
    ./build.sh --board smk37 [--only --modules cs1,scintilla,obervave] && modules/obervave/smk_check.py [SHOTDIR]
One OBERVAVE for both boards: on an SMK-37 it runs OberVave's own SMK-37 interface. Checked from the module's RAM: it
saw the board; the keys play with their velocity; FADER BANK switches the faders' bank and lights its LED; fader 4 in
bank B sets the synth's volume (CC 7's); a pad held is its step (the step view); two pads set as steps are lit (the
host's pad level 2); the mod wheel is the vibrato, the pitch wheel the bend. SHOTDIR: the LCD at three moments (PPM)."""
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

SRC = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(SRC / "tools"))
import dock  # noqa

FWSC = SRC / "build/fm1-dock-smk37.fwsc"
SYMS = (SRC / "build/modules/obervave/module.syms").read_text()
HOST = (SRC / "build/fm1-dock-smk37.syms").read_text()
OUT = Path(sys.argv[1]) if len(sys.argv) > 1 else None
fails = []


def at(text, name):
    return int(re.search(rf"^([0-9a-f]{{8}}) .*\s{name}$", text, re.M).group(1), 16) - dock.RAM_BASE


def live(ms, keys, flash, usb=None, shot=None):
    with tempfile.TemporaryDirectory() as wd:
        (Path(wd) / "work").mkdir()
        env = dict(os.environ, FM1_BENCH_KEYS=",".join(keys), FM1_DUMPRAM=str(Path(wd) / "ram.bin"))
        args = [str(dock.live()), "--fwsc", str(FWSC), "--shot", str(ms), "--flash", str(flash), "--lcd-only"]
        if usb is not None:
            (Path(wd) / "usb.txt").write_text(";".join(usb))
            env["FM1_USB_SEND"] = "@" + str(Path(wd) / "usb.txt")
            args.append("--usb")
        r = subprocess.run(args, cwd=wd, capture_output=True, text=True, env=env)
        if r.returncode or "halt" in r.stdout + r.stderr:
            raise SystemExit(f"fm1-live: {r.stdout[-2000:]}{r.stderr[-2000:]}")
        if shot and OUT:
            shutil.copy(Path(wd) / "work/lcd.ppm", OUT / shot)
        ram = (Path(wd) / "ram.bin").read_bytes()
        out = [bytes.fromhex(ln.split("usb in:")[1].replace(" ", "")) for ln in r.stdout.splitlines() if "usb in:" in ln]
        return r.stdout, dock.read_log(ram), ram, out


def check(name, ok, why):
    print(f"  {'ok  ' if ok else 'FAIL'} {name}: {why}")
    if not ok:
        fails.append(name)


def u8(ram, s, n=1):
    a = at(SYMS, s)
    return list(ram[a:a + n])


def i32(ram, s):
    return struct.unpack_from("<i", ram, at(SYMS, s))[0]


PICK = ["900:patch", "1000:patch^", "1400:e1:-40", "2300:e1:4", "2600:scale", "2700:scale^"]   # OBERVAVE, 3rd module
T = 6500
with tempfile.TemporaryDirectory() as td:
    flash = Path(td) / "flash.bin"
    # 1: started, board seen; keys with velocity; FADER BANK lit; fader 4 in bank B = the synth's volume
    ev = PICK + [f"{T}:k12@30", f"{T+200}:k12^", f"{T+400}:k14@120", f"{T+600}:k14^",
                 f"{T+800}:faderbank", f"{T+900}:faderbank^", f"{T+1200}:a19:300", f"{T+1500}:a19:600"]
    o, log, ram, _ = live(T + 2200, ev, flash, shot="smk_bankB.ppm")
    check("start", "started 00000003" in log and u8(ram, "obv_smk") == [1], f"OBERVAVE started (slot 3), obv_smk {u8(ram, 'obv_smk')}")
    kv = u8(ram, "obv_kvel", 27)
    check("velocity", 0 < kv[7] < kv[9], f"keys k12 (F3 + 7) / k14 velocities {kv[7]} {kv[9]}")
    check("fader bank", u8(ram, "smk_bank") == [1] and ram[at(HOST, "fm1_led") + 1] == 1,
          f"FADER BANK: bank {u8(ram, 'smk_bank')}, its LED {ram[at(HOST, 'fm1_led') + 1]}")
    check("fader B4 volume", i32(ram, "ctl_cc7") != 127, f"fader 4 in bank B: ctl_cc7 {i32(ram, 'ctl_cc7')} (faders {u8(ram, 'obv_fader', 4)})")
    # 2: bank A fader 1 = CUTOFF (seen on the overlay); a pad held is a step (held bit); let go: the step is set (pad lit)
    flash2 = Path(td) / "f2.bin"
    ev = PICK + [f"{T}:a16:200", f"{T+300}:a16:900", f"{T+600}:a8:700"]
    o, log, ram, _ = live(T + 1300, ev, flash2, shot="smk_pad_held.ppm")
    check("pad held", u8(ram, "smk_pads_held", 4)[1] == 1, f"pad 9 (bottom left) held: smk_pads_held {u8(ram, 'smk_pads_held', 4)}")
    flash3 = Path(td) / "f3.bin"
    ev = PICK + [f"{T}:k12@100", f"{T+200}:k12^", f"{T+600}:a8:700", f"{T+900}:a8:0", f"{T+1300}:a0:700", f"{T+1500}:a0:0"]
    o, log, ram, usb = live(T + 2200, ev, flash3, usb=[], shot="smk_steps.ppm")
    pw = u8(ram, "obv_pad_want", 16)
    pl = list(ram[at(HOST, "smk_pad_light"):at(HOST, "smk_pad_light") + 16])
    check("steps lit", pw[8] == 2 and pw[0] == 2 and pl[8] == 2 and pl[0] == 2, f"pads 1 and 9 set as steps: wanted {pw}, host {pl}")
    # 3: wheels: the mod wheel (CC 1) the vibrato, the bend
    flash4 = Path(td) / "f4.bin"
    ev = PICK + [f"{T}:a21:300", f"{T+400}:a20:950"]
    o, log, ram, _ = live(T + 900, ev, flash4)
    check("wheels", i32(ram, "ctl_vib") > 0 and i32(ram, "ctl_bend") != 0, f"ctl_vib {i32(ram, 'ctl_vib')}, ctl_bend {i32(ram, 'ctl_bend')}")
print("FAILED:", fails if fails else "none")
sys.exit(1 if fails else 0)
