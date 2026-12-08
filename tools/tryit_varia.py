#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""VARIA's "Try it in the browser" (docs/varia/tryit.js): fm1-emu's page boots fm1-dock with VARIA installed, the
public set of 56 patches in its banks, the song Lift Off in its song banks and VARIA picked, and plays it.

fm1-emu's page (web/tryout.js) takes ?flash= (sectors laid over the package's fresh flash) and ?script= (input on
the emulated clock), from its own origin only: the site's files at joakimeriksson.github.io/fm1-dock/varia/tryit/,
beside fm1-emu's page at /fm1-emu/. The flash is laid out for one package, pinned beside it (docs/varia/tryit/, the
release's own file; index.json has its SHA-256): the page boots it with ?package=, so a later release on the site's
fw/ does not move the room and the tables the flash was made for.

How the flash is made, in fm1-emu's fm1-live (FM1_LIVE, default ~/work/fm1-emu/target/release/fm1-live):
  FM-1:    VARIA deployed as the catalog's Try it lays a module down (tools/tryit.py sectors_for: dock.c's d_commit),
           then fm1-dock boots with it and gets, through the DIN jack (paced, nothing answers there): the song's
           banks (BANK_WRITE, as tools/dock.py bank-put sends them), SELECT VARIA (kept for the next boot), the set
           (MODULE frames, as modules/varia/send.py sends it): VARIA keeps it in its banks;
  SMK-37:  it has no DIN jack: the same over USB-MIDI (FM1_USB_SEND), with the deploy itself as tools/dock.py deploy
           sends it (BEGIN, DATA, COMMIT: fm1-dock places it).
The sectors that differ from the package's fresh flash are the ?flash= file (records of a u32 offset and 4096 bytes,
at most 256). The scripts are the unit's own keys only (no MIDI: fm1-emu's page has no USB entries in a script).

  tools/tryit_varia.py OUT_DIR --fwsc PKG [--smk37 PKG] [--check DIR] [--mhz 240]
      OUT_DIR/varia-fm1.flash, play-fm1.txt (FX x8 to the TRACKER, GLO the song view, PLAY: the song from the top);
      with --smk37: varia-smk37.flash, play-smk37.txt; the packages copied in; index.json for the page;
      --check DIR: each flash booted again in fm1-live at --mhz, the script played: DIR/<board>.wav, .png (it
      fails if a second after 6 s is silent)
  e.g. (gh release download v1.0.1 -R joakimeriksson/fm1-dock -p 'fm1-dock-1.0.1.fwsc' -p 'fm1-dock-1.0.1-smk37.fwsc')
      tools/tryit_varia.py docs/varia/tryit --fwsc fm1-dock-1.0.1.fwsc --smk37 fm1-dock-1.0.1-smk37.fwsc --check build/tryit
The same inputs make the same files, byte for byte (fm1-live is deterministic)."""
import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import wave
from pathlib import Path

SRC = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SRC / "tools"))
import hbdeploy as hd  # noqa: E402
import tryit  # noqa: E402

DOCK = SRC / "docs/modules/varia.dock"
SET = SRC / "modules/varia/sets/varia-public-56.vaz"
SONG = SRC / "modules/varia/songs/lift-off.hbk"
SECTOR = 4096
MAX_SECTORS = 256                               # fm1-emu web/tryout.js parseSectors

# the visitor's script: from VARIA's PLAY page, FX eight times to the TRACKER page (MULTI's PATCHES, LEVELS, KEYS,
# the DRUMS pages to KIT, then TRACKER), GLO its song view, PLAY: the song from the top. Then the unit is the visitor's.
PLAY_FM1 = ["FX"] * 8 + ["GLO", "PLAY"]
PLAY_SMK = ["FX"] * 8 + ["GLOBE", "SEQPLAY"]
SCRIPT_AT, SCRIPT_STEP = 2500, 250              # ms after the boot (VARIA is up by ~1.2 s), between the presses


def live():
    p = Path(os.environ.get("FM1_LIVE", Path.home() / "work/fm1-emu/target/release/fm1-live"))
    if not p.exists():
        raise SystemExit(f"no fm1-live at {p} (build fm1-emu: cargo build --release, or set FM1_LIVE)")
    return p


def run(pkg, flash, ms, keys=(), usb=None, wav=None, mhz=240, shot=None):
    """fm1-live on pkg for ms emulated ms from (and back into) the flash file: (its report, fm1-dock's log)"""
    import dock as dock_py
    with tempfile.TemporaryDirectory() as wd:
        w = Path(wd)
        (w / "work").mkdir()
        (w / "keys.txt").write_text(",".join(keys))
        env = dict(os.environ, FM1_BENCH_KEYS=f"@{w / 'keys.txt'}", FM1_DUMPRAM=str(w / "ram.bin"))
        cmd = [str(live()), "--fwsc", str(Path(pkg).resolve()), "--mhz", str(mhz), "--flash", str(Path(flash).resolve())]
        if usb:
            (w / "usb.txt").write_text(";".join(usb))
            env["FM1_USB_SEND"] = f"@{w / 'usb.txt'}"
            cmd.append("--usb")
        if shot:
            cmd += ["--shot", str(ms)]
        else:
            cmd += ["--bench", str(ms)]
            env["FM1_BENCH_WAV"] = str(wav) if wav else os.devnull
        r = subprocess.run(cmd, cwd=wd, capture_output=True, text=True, env=env)
        if r.returncode:
            sys.stderr.write(r.stdout + r.stderr)
            raise SystemExit("fm1-live failed")
        if shot:
            from PIL import Image
            Image.open(w / "work/panel.ppm").save(shot)
        ram = w / "ram.bin"
        return r.stdout + r.stderr, dock_py.read_log(ram.read_bytes()) if ram.exists() else ""


def fresh(pkg):
    """the package's fresh flash, as fm1-emu lays it (fm1-live, 1 ms: nothing written yet)"""
    with tempfile.TemporaryDirectory() as wd:
        f = Path(wd) / "fresh.bin"
        run(pkg, f, 1)
        return f.read_bytes()


def diff(a, b):
    return {o: b[o:o + SECTOR] for o in range(0, len(a), SECTOR) if a[o:o + SECTOR] != b[o:o + SECTOR]}


def din(t, cmd, seq, payload, out):
    """one frame into the DIN jack at t; the time its last byte is in"""
    f = hd.frame(cmd, seq, payload)
    out.append(f"{int(t)}:m{f.hex()}")
    return t + len(f) * hd.BYTE_MS


def steps(blob):
    """modules/varia/send.py's MODULE steps (hbdeploy.send_file's): B [size][arg], D [at][bytes], E"""
    st = [b"B" + struct.pack("<II", len(blob), 0)]
    st += [b"D" + struct.pack("<I", at) + blob[at:at + hd.CHUNK] for at in range(0, len(blob), hd.CHUNK)]
    return st + [b"E"]


def install_fm1(pkg, dock, vaz, song, work):
    """the FM-1's flash with VARIA, the set and the song: (fresh flash, installed flash, fm1-live's report)"""
    base = fresh(pkg)
    room = tryit.package_room(pkg)
    flash = bytearray(base)
    for at, data in tryit.sectors_for(dock, (), room).items():     # the catalog's deploy (dock.c d_commit)
        flash[at:at + SECTOR] = data
    keys, t, seq = [], 1500.0, 0                  # fm1-dock takes SysEx from ~350 ms
    for e in hd.hbk_unpack(song):                 # the song's banks first, VARIA not running yet (bank-put)
        for st in hd.bank_write_frames(e["name"], e["idx"], e["data"]):
            t = din(t, hd.BANK_WRITE, seq, st, keys) + (800 if st[:1] in (b"B", b"E") else 20)
            seq += 1
    t = din(t + 500, hd.SELECT, seq, hd.name24(hd.module_info(dock)[0]), keys) + 3000   # VARIA picked, kept
    seq += 1
    for st in steps(vaz):                         # the set, to VARIA (it writes its banks at E)
        t = din(t, hd.MODULE, seq, st, keys) + (300 if st[:1] in (b"B", b"E") else 20)
        seq += 1
    end = int(t + 6000)                           # (VARIA's banks and its settings record written by then)
    f = work / "install-fm1.bin"
    f.write_bytes(flash)
    rep, log = run(pkg, f, end, keys, shot=work / "install-fm1.png")
    return base, f.read_bytes(), log


def install_smk37(pkg, dock, vaz, song, work):
    """the SMK-37's: everything over USB-MIDI (no DIN jack), the deploy as tools/dock.py deploy sends it"""
    base = fresh(pkg)
    ent, t, seq = [], 1500, 0
    for cmd, payload in hd.deploy_frames(dock):   # (each DATA three times: fm1-live's USB drops one in a hundred
        if cmd == hd.COMMIT:                      # sent back to back, as tools/dock.py would ask again; twice
            t += 400                              # lost both copies of one, a module 208 bytes longer)
        for _ in range(3 if cmd == hd.DATA else 1):
            ent.append(f"{t}:{hd.frame(cmd, seq, payload).hex()}")
            seq += 1
            t += 600 if cmd == hd.BEGIN else 25
    t += 3000
    for e in hd.hbk_unpack(song):
        for st in hd.bank_write_frames(e["name"], e["idx"], e["data"]):
            for _ in range(2 if st[:1] == b"D" else 1):
                ent.append(f"{t}:{hd.frame(hd.BANK_WRITE, seq, st).hex()}")
                seq += 1
                t += 800 if st[:1] in (b"B", b"E") else 25
    t += 500
    ent.append(f"{t}:{hd.frame(hd.SELECT, seq, hd.name24(hd.module_info(dock)[0])).hex()}")
    seq += 1
    t += 3000
    for st in steps(vaz):                         # (VARIA takes a D again: the last one, its answer lost)
        for _ in range(2 if st[:1] == b"D" else 1):
            ent.append(f"{t}:{hd.frame(hd.MODULE, seq, st).hex()}")
            seq += 1
            t += 300 if st[:1] in (b"B", b"E") else 100
    end = t + 6000
    f = work / "install-smk37.bin"
    f.write_bytes(base)
    rep, log = run(pkg, f, end, usb=ent, shot=work / "install-smk37.png")
    return base, f.read_bytes(), log


def script(buttons):
    out = []
    for i, b in enumerate(buttons):
        t = SCRIPT_AT + i * SCRIPT_STEP
        out += [f"{t}:{b}", f"{t + 100}:{b}^"]
    return ",".join(out) + "\n"


def sector_file(secs):
    if not 0 < len(secs) <= MAX_SECTORS:
        raise SystemExit(f"{len(secs)} sectors: the page takes 1..{MAX_SECTORS}")
    return b"".join(struct.pack("<I", at) + d for at, d in sorted(secs.items()))


def check(board, pkg, base, secs, text, out, mhz, seconds=20):
    """the flash booted again from fresh with the sectors over it, the script played: audio, the panel"""
    flash = bytearray(base)
    for at, d in secs.items():
        flash[at:at + SECTOR] = d
    with tempfile.TemporaryDirectory() as wd:
        f, raw = Path(wd) / "f.bin", Path(wd) / "a.raw"
        f.write_bytes(flash)
        keys = text.strip().split(",")
        rep, _ = run(pkg, f, seconds * 1000, keys, wav=raw, mhz=mhz)
        pcm = raw.read_bytes()
        f.write_bytes(flash)
        run(pkg, f, seconds * 1000, keys, mhz=mhz, shot=out / f"{board}.png")
    with wave.open(str(out / f"{board}.wav"), "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(44100)
        w.writeframes(pcm)
    s = struct.unpack(f"<{len(pcm) // 2}h", pcm)
    peaks = [max((abs(x) for x in s[2 * 44100 * i:2 * 44100 * (i + 1)]), default=0) for i in range(len(s) // 88200)]
    print(f"{board}: peak per second: {' '.join(map(str, peaks))}")
    for ln in rep.splitlines():
        if "emulated at" in ln or "starved" in ln:
            print(f"{board}: {ln.strip()}")
    return peaks


def installed(board, log, song, patches):
    """what fm1-dock's log says the install did: VARIA took the set (its patches), the song's banks and the set's saved"""
    m = re.search(r"varia: pack in, patches ([0-9a-f]{8})", log)
    saved = len(re.findall(r"bank saved", log))
    want = len(hd.hbk_unpack(song)) + 1
    if not m or int(m.group(1), 16) != patches or saved < want:
        sys.stderr.write(log + "\n")
        raise SystemExit(f"{board}: the install did not go through (the set: {m and int(m.group(1), 16)} patches, "
                         f"{saved} banks saved of {want})")


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("out")
    ap.add_argument("--fwsc", required=True, help="fm1-dock's FM-1 package the flash is laid out for")
    ap.add_argument("--smk37", help="fm1-dock's SMK-37 package: the SMK-37's flash too")
    ap.add_argument("--dock", default=str(DOCK))
    ap.add_argument("--set", default=str(SET))
    ap.add_argument("--song", default=str(SONG))
    ap.add_argument("--patches", type=int, default=56, help="the patches in the set (the public set: 56)")
    ap.add_argument("--check", help="DIR: boot each flash again and play the script (audio, panel)")
    ap.add_argument("--mhz", type=int, default=240)
    a = ap.parse_args(argv)
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    dock, vaz, song = Path(a.dock).read_bytes(), Path(a.set).read_bytes(), Path(a.song).read_bytes()
    index = {"mhz": a.mhz, "module": hd.module_info(dock)[0], "song": Path(a.song).stem,
             "set": Path(a.set).name, "boards": {}}
    boards = [("fm1", a.fwsc, install_fm1, PLAY_FM1)] + ([("smk37", a.smk37, install_smk37, PLAY_SMK)] if a.smk37 else [])
    with tempfile.TemporaryDirectory() as wd:
        for board, pkg, install, buttons in boards:
            pkg = Path(pkg)
            base, done, log = install(pkg, dock, vaz, song, Path(wd))
            installed(board, log, song, a.patches)
            secs = diff(base, done)
            (out / f"varia-{board}.flash").write_bytes(sector_file(secs))
            text = script(buttons)
            (out / f"play-{board}.txt").write_text(text)
            if pkg.resolve() != (out / pkg.name).resolve():     # the package the flash is for, beside it
                shutil.copy(pkg, out / pkg.name)
            raw = pkg.read_bytes()
            ver = re.search(r"fm1-dock-(\d+\.\d+\.\d+)", pkg.name)
            index["boards"][board] = {"package": pkg.name, "name": f"fm1-dock {ver.group(1) if ver else ''}".strip(),
                                      "sha256": hashlib.sha256(raw).hexdigest(), "flash": f"varia-{board}.flash",
                                      "sectors": len(secs), "script": f"play-{board}.txt"}
            print(f"{board}: {pkg.name} ({index['boards'][board]['sha256'][:12]}): {len(secs)} sectors "
                  f"({', '.join(f'{o:#x}' for o in sorted(secs)[:4])} .. {max(secs):#x})")
            if a.check:
                ck = Path(a.check)
                ck.mkdir(parents=True, exist_ok=True)
                shutil.copy(Path(wd) / f"install-{board}.png", ck / f"install-{board}.png")
                peaks = check(board, pkg, base, secs, text, ck, a.mhz)
                if not all(peaks[6:]):
                    raise SystemExit(f"{board}: the song is not heard (a silent second after 6 s)")
    (out / "index.json").write_text(json.dumps(index, indent=1) + "\n")


if __name__ == "__main__":
    main(sys.argv[1:])
