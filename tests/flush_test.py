#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The settings' flash writes never break the sound (issue #71 "crackle & pop"): fm1-dock in fm1-live (headless) with
the flash timed as a chip is (FM1_FLASH_TIMED=ERASE_US,PROG_US: an erase or a page program keeps the chip busy that
long, and fm1_flash.h waits for it with the interrupts off, so no block is rendered meanwhile).
  ./build.sh && tests/flush_test.py [--bin build/fm1-dock_xip.bin] [--erase-us 45000] [--prog-us 700]
FM1_LIVE: an fm1-live that times the flash (fm1-emu with FM1_FLASH_TIMED; one without it erases at once and the test
says so). Cases, each on a fresh flash, the built-in sine:
  held      a MIDI note held 5 s, OCT+ pressed meanwhile (a setting changed): no half of the sound starves while it
            plays (the halves starved as many as with no change at all), the settings saved once it is quiet, and
            in the flash (the octave kept through a power-off)
  back      OCT+ (saved), then OCT+ and OCT- (changed and changed back), nothing plays: no second erase, the log
            says so
  idle      OCT+ alone, nothing plays: saved about 2 s later, as before
  switch    the first slot's module picked, then a note held to the end (never quiet): the pick written as the
            module starts, before it sounds
The starved halves are fm1-emu's count (refill.rs): a sounding half the DMA played twice."""
import argparse
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

SRC = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SRC / "tools"))
import dock  # noqa: E402
sys.path.insert(0, str(SRC / "tests"))
import emu_test as et  # noqa: E402

SETTINGS_AT = 0x95000                           # dock.c, the FM-1's
NOTE_ON, NOTE_OFF = "m903c64", "m803c00"        # C4 into the DIN jack
failures = []


def run(case, keys, ms, a, out):
    """one --bench run on a fresh flash: (starved halves, flash ops, the host's log, the flash after)"""
    d = out / case
    d.mkdir(parents=True, exist_ok=True)
    flash = d / "flash.bin"
    flash.unlink(missing_ok=True)
    env = dict(os.environ, FM1_BENCH_KEYS=keys, FM1_BENCH_JSON=str(d / "bench.json"), FM1_DUMPRAM=str(d / "ram.bin"),
               FM1_BENCH_WAV=str(d / "audio.raw"))
    if a.erase_us:
        env["FM1_FLASH_TIMED"] = f"{a.erase_us},{a.prog_us}"
    with tempfile.TemporaryDirectory() as wd:
        (Path(wd) / "work").mkdir()
        r = subprocess.run([str(dock.live()), "--bin", str(Path(a.bin).resolve()), "--bench", str(ms), "--flash",
                            str(flash)], cwd=wd, capture_output=True, text=True, env=env)
    if r.returncode:
        raise SystemExit(f"{case}: fm1-live failed\n{r.stdout}{r.stderr}")
    m = re.search(r"^flash: (\d+) erases", r.stdout, re.M)
    log = dock.read_log((d / "ram.bin").read_bytes())
    (d / "log.txt").write_text(log + "\n")
    starved = json.loads((d / "bench.json").read_text())["starvedHalves"]
    return starved, int(m.group(1)) if m else 0, log, flash.read_bytes() if flash.exists() else b""


def saves(log):
    """[(ms, erase us or None)]: the host's settings writes in the log"""
    return [(int(t), int(v, 16) if v else None)
            for t, v in re.findall(r"^(\d+) settings saved(?:, the erase took \(us\) ([0-9a-f]+))?$", log, re.M)]


def kept_oct(fl):
    """the octave in the flash's settings record (st_t: magic, len, crc, sel_key, oct), None: no record"""
    if len(fl) < SETTINGS_AT + 20:
        return None
    magic, _, _, _, oct_ = struct.unpack_from("<IIIIi", fl, SETTINGS_AT)
    return oct_ if magic == 0x53425248 else None


def check(case, ok, why):
    print(f"  {'ok  ' if ok else 'FAIL'} {case}: {why}")
    if not ok:
        failures.append(case)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--bin", default=str(SRC / "build" / "fm1-dock_xip.bin"))
    ap.add_argument("--erase-us", type=int, default=45000, help="a 4 KiB erase (a generic NOR: 45 ms typical)")
    ap.add_argument("--prog-us", type=int, default=700, help="a page program")
    ap.add_argument("--out", default=str(SRC / "build" / "flush"))
    a = ap.parse_args()
    out = Path(a.out)
    syms = Path(a.bin).resolve().parent / "fm1-dock.syms"   # (the log's place in RAM: the build's symbols, beside it)
    m = re.search(r"^([0-9a-f]{8}) .*\shb_nv$", syms.read_text(), re.M) if syms.exists() else None
    if m:
        dock.nv_addr = lambda ram: int(m.group(1), 16) - dock.RAM_BASE
    held = f"800:{NOTE_ON},1000:1,1050:1^,6000:{NOTE_OFF}"
    base, _, _, _ = run("control", f"800:{NOTE_ON},6000:{NOTE_OFF}", 9500, a, out)
    starved, ops, log, fl = run("held", held, 9500, a, out)
    sv = saves(log)
    timed = any(us and us >= a.erase_us // 2 for _, us in sv)
    print(f"  the control (the note, no change): {base} starved halves")
    print(f"  held: {starved} starved halves, {ops} flash ops, saves at {[t for t, _ in sv]} ms, "
          f"erase {[us for _, us in sv]} us")
    if a.erase_us and sv and sv[0][1] is not None and not timed:
        print("  (this fm1-live erases at once: FM1_FLASH_TIMED is not modelled, the starved halves prove nothing)")
    check("held", starved <= base and sv and all(t > 6000 for t, _ in sv),
          f"the note sounds clean through the change ({starved} starved, the control {base}); saved after it ends")
    check("held_kept", kept_oct(fl) == 1, f"the octave in the flash: {kept_oct(fl)} (1: OCT+ kept)")
    _, ops, log, fl = run("back", "1000:1,1050:1^,4500:1,4550:1^,4800:0,4850:0^", 8500, a, out)
    sv = saves(log)
    check("back", len(sv) == 1 and sv[0][0] < 4500 and re.search(r"^(\d+) settings as kept: not written$", log, re.M)
          and kept_oct(fl) == 1, f"OCT+ (saved at {[t for t, _ in sv]} ms), then OCT+ and OCT- again: "
          f"{'not written (the same bytes)' if 'settings as kept' in log else 'written again'}, the octave kept "
          f"{kept_oct(fl)}")
    _, ops, log, fl = run("idle", "1000:1,1050:1^", 5000, a, out)
    sv = saves(log)
    check("idle", len(sv) == 1 and 3000 <= sv[0][0] <= 4000 and kept_oct(fl) == 1,
          f"OCT+ alone: saved at {[t for t, _ in sv]} ms, the octave kept {kept_oct(fl)}")
    # a module switch, then a note held to the end (the sound never quiet): the pick is written as the module starts
    et.APP = Path(a.bin).resolve()
    names = [n for n, _, _ in et.slots()]
    pick = "700:8,750:8^,900:e6:1,1100:8,1150:8^"   # (emu_test.py pick: the list's second line, the first slot)
    starved, ops, log, fl = run("switch", f"{pick},1600:{NOTE_ON}", 6000, a, out)
    sv = saves(log)
    st_at = m_st.group(1) if (m_st := re.search(r"^([0-9a-f]{8}) .*\sst$", syms.read_text(), re.M)) else None
    ram_key = struct.unpack_from("<I", (out / "switch" / "ram.bin").read_bytes(), int(st_at, 16) - dock.RAM_BASE + 12)[0] \
        if st_at else None
    fl_key = struct.unpack_from("<I", fl, SETTINGS_AT + 12)[0] if len(fl) > SETTINGS_AT + 16 else None
    check("switch", len(sv) == 1 and 1100 <= sv[0][0] < 1600 and ram_key is not None and fl_key == ram_key,
          f"{names[0]} picked, then a note held to the end: saved at {[t for t, _ in sv]} ms (as it started), the pick "
          f"in the flash {fl_key:#x} (in RAM {ram_key:#x}); {starved} starved halves")
    print(f"{len(failures)} failure(s)" if failures else "settings writes clean")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
