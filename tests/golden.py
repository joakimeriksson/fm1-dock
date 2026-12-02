#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Golden traces (docs/INPUT-PLAN.md, step 1): every synth played the same scripted session in fm1-emu, its audio
and its MIDI out kept, so a change to the host's input path (or a synth's move to ASK) can be checked to play
exactly as before.

  tests/golden.py record [NAME ...] [--board fm1|smk37] [--extra DIR/NAME.dock ...]
        the reference: tests/golden/BOARD.json (the audio's hash, the MIDI out with its times; in git) and
        build/golden/BOARD/ref/NAME.raw (the audio, s16le stereo 44.1 kHz, to see where a later run differs)
  tests/golden.py check  [NAME ...] [--board ...] [--extra ...] [--bin XIP.bin | --fwsc PKG.fwsc]
        the same session now; exit 1 if any differs (its audio then in build/golden/BOARD/now/)
  tests/golden.py list   [--board ...] [--extra ...]
        the synths and where each comes from

NAME is the synth's module name (VARIA, B3 ORGAN, ...; any case, spaces or not); none: all of them. The synths are
the package's built-ins and every build/modules/*.dock that is a synth (not an effect, BLUETOOTH or BIG SCREEN);
--extra adds a .dock from elsewhere (VARIA: ../fm1-harbor-va/build/modules/varia.dock). A deployed synth goes into
a flash file once (build/golden/BOARD/flash/, kept while its .dock is the same: the FM-1's through the DIN jack,
the SMK-37's over USB, as each is deployed) and each run boots from a copy of it.

The sessions (session_fm1, session_smk37): single keys, sensed velocities, a chord, a legato overlap, the octave
up and down, a key held across an octave change (the stranded-note case, INPUT-PLAN 7.2), MIDI in on channels 1
and 2 (the FM-1's DIN jack, the SMK-37's USB); on the SMK-37 also the outer keys (one held across an octave
change), two pads, a fader and both wheels. Each run is fm1-live --shot with a computer on USB: what it records is
the USB audio and the USB-MIDI the unit sends. fm1-live is deterministic (the same image and session give the
same bytes), so "the same" is exact: the audio byte for byte, every MIDI message at its millisecond. When a run
differs, check says from when and how much, so a timing shift shows as one.

The runs are with FM1_ADC_QUIET (fm1-live 2026-11-29 and later: FM1_LIVE points at one): the FM-1's key pills read
without their count of noise, so a held key's pressure is steady. With the noise, what a pressure-played synth
(VECTOR37, FIMBA) or the keys' aftertouch did depended on when the main loop read it: any change to the host's code
moved that, and a host that played exactly as before showed up as a difference."""
import argparse
import concurrent.futures
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

SRC = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SRC / "tools"))
import hbmod  # noqa: E402

NOT_SYNTHS = {"ble", "mirror", "play", "sine"}  # (and every fx*: effects)


def tapper(s, t):
    """(tap(key, ms, vel), now()): presses appended to s from t"""
    st = {"t": t}
    def tap(key, ms, vel=None, gap=150):
        s.append(f"{st['t']}:{key}" + (f"@{vel}" if vel else ""))
        s.append(f"{st['t'] + ms}:{key}^")
        st["t"] += ms + gap
    return tap, st


def session_fm1(t0=1500):
    """the FM-1's: note keys 14 + n (n 0: F3 .. 26: G5), OCT- 0, OCT+ 1, MIDI in through the DIN jack"""
    def k(n):
        return 14 + n
    s = []
    tap, st = tapper(s, t0)
    for n in (0, 7, 12):                        # single keys, the default velocity
        tap(k(n), 400)
    for v in (30, 120):                         # sensed velocities, soft and hard
        tap(k(12), 400, v)
    t = st["t"]
    for n in (12, 16, 19):                      # a chord, held 600 ms
        s.append(f"{t}:{k(n)}")
    s += [f"{t + 600}:{k(n)}^" for n in (12, 16, 19)]
    t += 750
    s += [f"{t}:{k(12)}", f"{t + 300}:{k(14)}", f"{t + 600}:{k(12)}^", f"{t + 900}:{k(14)}^"]   # legato overlap
    st["t"] = t + 1050
    tap(1, 50)                                  # OCT+: a key an octave up
    tap(k(12), 400)
    tap(0, 50)                                  # OCT- twice: an octave down
    tap(0, 50)
    tap(k(12), 400)
    tap(1, 50)                                  # (back to 0)
    t = st["t"]
    s.append(f"{t}:{k(12)}")                    # a key held across OCT+: it must end, not hang
    s += [f"{t + 200}:1", f"{t + 250}:1^", f"{t + 500}:{k(12)}^", f"{t + 700}:0", f"{t + 750}:0^"]
    t += 1000
    for ch, note in ((0, 0x3C), (1, 0x40)):     # MIDI in, the DIN jack: channel 1, then 2
        s += [f"{t}:m{0x90 | ch:02x}{note:02x}64", f"{t + 400}:m{0x80 | ch:02x}{note:02x}00"]
        t += 550
    return ",".join(s), t + 800, []             # (and the tail; no USB-MIDI in)


def session_smk37(t0=6000):
    """the SMK-37's: keys kN (N 0: C3 .. 36: C6; the middle 27, F3 .. G5, are k5 .. k31), octave- / octave+, the pads
    a0 .. a15, fader 1 a16, the wheels a20 / a21; MIDI in over USB. From 6000 ms: OBERVAVE (a built-in) starts late"""
    s = []
    tap, st = tapper(s, t0)
    for n in (5, 12, 17):                       # middle keys
        tap(f"k{n}", 400, 100)
    for v in (30, 120):
        tap("k17", 400, v)
    t = st["t"]
    for n in (17, 21, 24):                      # a chord
        s.append(f"{t}:k{n}@100")
    s += [f"{t + 600}:k{n}^" for n in (17, 21, 24)]
    t += 750
    s += [f"{t}:k17@100", f"{t + 300}:k19@100", f"{t + 600}:k17^", f"{t + 900}:k19^"]   # legato overlap
    st["t"] = t + 1050
    tap("octave+", 50)
    tap("k17", 400, 100)
    tap("octave-", 50)
    tap("octave-", 50)
    tap("k17", 400, 100)
    tap("octave+", 50)
    t = st["t"]
    s += [f"{t}:k17@100", f"{t + 200}:octave+", f"{t + 250}:octave+^", f"{t + 500}:k17^", f"{t + 700}:octave-",
          f"{t + 750}:octave-^"]                # a middle key held across OCTAVE+
    st["t"] = t + 1000
    for n, v in ((0, 100), (36, 100), (2, 50)): # the outer keys: C3, C6, D3
        tap(f"k{n}", 400, v)
    t = st["t"]
    s += [f"{t}:k0@100", f"{t + 200}:octave+", f"{t + 250}:octave+^", f"{t + 500}:k0^", f"{t + 700}:octave-",
          f"{t + 750}:octave-^"]                # an outer key held across OCTAVE+
    t += 1000
    s += [f"{t}:a0:700", f"{t + 300}:a0:0", f"{t + 500}:a9:400", f"{t + 800}:a9:0",   # two pads
          f"{t + 1000}:a16:800", f"{t + 1500}:a21:300", f"{t + 1900}:a21:629",         # fader 1, a wheel and back
          f"{t + 2200}:a20:950", f"{t + 2700}:a20:535"]                                # the other wheel and back
    t += 3000
    usb = []
    for ch, note in ((0, 0x3C), (1, 0x40)):     # MIDI in over USB: channel 1, then 2
        usb += [f"{t}:{0x90 | ch:02x}{note:02x}64", f"{t + 400}:{0x80 | ch:02x}{note:02x}00"]
        t += 550
    return ",".join(s), t + 800, usb


# synths whose sound follows their own measured CPU time (they shed voices when a block runs long): the flash cache,
# so the host's code layout, moves it whatever the host plays. Their MIDI out must be the same; their audio is said
ADAPTIVE = {"VECTOR37": "sheds voices by its render time (cpu_guard)"}
MIDI_SLACK_MS = 2                               # a message sent from the main loop: its timing moves with any change

# synths silent until PLAY (drones): PLAY first, so the session's keys shape a sound
PRELUDE = {"ARTIHIVE": "PLAY", "NIAGARA": "PLAY"}

BOARDS = {
    "fm1": dict(xip="fm1-dock_xip.bin", fwsc=None, session=session_fm1, deploy="din", play="12", t_play=1300,
                pick=lambda line: f"700:8,750:8^,900:e6:{line},1100:8,1150:8^"),
    "smk37": dict(xip="fm1-dock-smk37_xip.bin", fwsc="fm1-dock-smk37.fwsc", session=session_smk37, deploy="usb",
                  play="seqplay", t_play=5800,
                  pick=lambda line: f"900:patch,1000:patch^,1400:e1:-40,2300:e1:{line + 1},2600:scale,2700:scale^"),
}


class Board:
    def __init__(self, name, bin_=None, fwsc=None):
        b = BOARDS[name]
        self.name, self.pick, self.deploy_by = name, b["pick"], b["deploy"]
        self.prelude = {n: f"{b['t_play']}:{b['play']},{b['t_play'] + 50}:{b['play']}^" for n in PRELUDE}
        self.xip = Path(bin_).resolve() if bin_ else SRC / "build" / b["xip"]
        self.fwsc = Path(fwsc).resolve() if fwsc else SRC / "build" / b["fwsc"] if b["fwsc"] else None
        self.keys, self.ms, self.usb = b["session"]()
        self.gold = SRC / "tests" / "golden" / f"{name}.json"
        self.work = SRC / "build" / "golden" / name

    def boot(self):
        return ["--fwsc", str(self.fwsc)] if self.fwsc else ["--bin", str(self.xip)]

    def builtins(self):
        """the package's modules, by name (the picker lists the built-in sine first, then these)"""
        img = self.xip.read_bytes()
        out = []
        for i in range(32):
            magic, at, size, crc = struct.unpack_from("<IIII", img, 0x14000 + 16 * i)
            if magic != 0x544F4C53:
                break
            h, _, _ = hbmod.parse(img[at - 0x02000000:at - 0x02000000 + size])
            out.append(h["name"])
        return out

    def synths(self, extra=()):
        """{NAME: None (the built-in sine), int (a built-in's picker line), Path (a .dock to deploy)}"""
        out = {"SINE": None}
        for i, n in enumerate(self.builtins()):
            out[n] = 1 + i
        for p in sorted((SRC / "build" / "modules").glob("*.dock")) + [Path(e).resolve() for e in extra]:
            if p.stem in NOT_SYNTHS or p.stem.startswith("fx"):
                continue
            h, _, _ = hbmod.parse(p.read_bytes())
            if h["flags"] & (hbmod.HB_F_FX | hbmod.HB_F_BLE | hbmod.HB_F_MIRROR | hbmod.HB_F_STAGE | hbmod.HB_F_PACK):
                continue
            out.setdefault(h["name"], p)
        return out

    def live(self, ms, keys, flash, usb=()):
        """fm1-live --shot with a computer on USB -> (its USB audio, [[ms, status, d1, d2]] its USB-MIDI out, the
        host's log)"""
        import dock
        with tempfile.TemporaryDirectory() as wd:
            (Path(wd) / "work").mkdir()
            env = dict(os.environ, FM1_BENCH_KEYS=keys, FM1_USB_WAV=str(Path(wd) / "usb.raw"),
                       FM1_DUMPRAM=str(Path(wd) / "ram.bin"), FM1_ADC_QUIET="1")
            if usb:
                (Path(wd) / "usb.txt").write_text(";".join(usb))
                env["FM1_USB_SEND"] = "@" + str(Path(wd) / "usb.txt")
            cmd = [str(dock.live()), *self.boot(), "--shot", str(ms), "--usb"] + (["--flash", str(flash)] if flash else [])
            r = subprocess.run(cmd, cwd=wd, env=env, capture_output=True, text=True)
            if r.returncode:
                raise RuntimeError(f"fm1-live: {(r.stdout + r.stderr)[-2000:]}")
            mo = []
            for m in re.finditer(r"\[\s*(\d+) ms\] usb in:((?:[ \t]+[0-9a-f]{2})+)", r.stdout + r.stderr):
                b = bytes.fromhex(m.group(2).replace(" ", "").replace("\t", ""))
                if b[:1] == b"\xf0":            # (a SysEx: the deploy's answers)
                    continue
                i = 0
                while i < len(b):               # (by each message's length: a program change is two bytes)
                    n = 1 if b[i] >= 0xF8 else 2 if b[i] & 0xF0 in (0xC0, 0xD0) else 3
                    if i + n > len(b):
                        break
                    if n > 1:                   # (clock and transport left out, as the references have them)
                        mo.append([int(m.group(1)), b[i], b[i + 1], b[i + 2] if n > 2 else 0])
                    i += n
            ram = Path(wd) / "ram.bin"
            self.last_ram = ram.read_bytes() if ram.exists() else b""   # (a test reads the host's state from it)
            log = dock.read_log(self.last_ram) if self.last_ram else ""
            return (Path(wd) / "usb.raw").read_bytes(), mo, log

    def flash_for(self, dock_, started=r"started 0000000[1-9a-f]|active module [1-9]", base=None):
        """a flash file with dock_ deployed (and started: the next power-on's log has `started`), kept by the .dock's
        hash; base: deployed onto that flash file (another's flash_for: PLAY, then BAND)"""
        import hbdeploy
        blob = dock_.read_bytes()
        key = hashlib.sha256(blob + (Path(base).read_bytes() if base else b"")).hexdigest()[:12]
        f = self.work / "flash" / f"{dock_.stem}{'-on-' + Path(base).stem if base else ''}-{key}.bin"
        if f.exists():
            return f
        f.parent.mkdir(parents=True, exist_ok=True)
        for old in f.parent.glob(f"{dock_.stem}{'-on-' + Path(base).stem.rsplit('-', 1)[0] if base else ''}-*.bin"):
            old.unlink()
        with tempfile.TemporaryDirectory() as wd:
            tmp = Path(wd) / "flash.bin"
            if base:
                shutil.copy(base, tmp)
            if self.deploy_by == "din":
                entries, done = hbdeploy.din_script(blob, 1000)
                _, _, log = self.live(int(done) + 8000, ",".join(entries), tmp)
            else:                               # (as tests/smk_test.py usb_deploy: each DATA twice, blind)
                usb, t = [], 1500
                for i, (cmd, payload) in enumerate(hbdeploy.deploy_frames(blob)):
                    if cmd == hbdeploy.COMMIT:
                        t += 400
                    for _ in range(2 if cmd == hbdeploy.DATA else 1):
                        usb.append(f"{t}:{hbdeploy.frame(cmd, i, payload).hex()}")
                        t += 600 + len(blob) // 64 if cmd == hbdeploy.BEGIN else 25   # (the erase: ~16 ms a KiB)
                _, _, log = self.live(t + 8000, "", tmp, usb)
            if "deploy: done" not in log:
                raise RuntimeError(f"{dock_.name}: the deploy did not finish:\n{log[-800:]}")
            _, _, log = self.live(4000, "", tmp)  # (it starts at power-on: its settings were written)
            if not re.search(started, log):
                raise RuntimeError(f"{dock_.name}: deployed, but the next power-on did not start it:\n{log[-800:]}")
            shutil.copy(tmp, f)
        return f

    def play(self, name, how):
        """the session on one synth -> (record, the audio)"""
        with tempfile.TemporaryDirectory() as wd:
            flash, keys = Path(wd) / "flash.bin", self.keys
            if isinstance(how, Path):
                shutil.copy(self.flash_for(how), flash)
            elif isinstance(how, int):
                keys = self.pick(how) + "," + keys
            elif not self.fwsc:
                flash = None
            if name in self.prelude:
                keys = self.prelude[name] + "," + keys
            pcm, mo, log = self.live(self.ms, keys, flash, self.usb)
            started = re.findall(r"^\s*\d+ started ([0-9a-f]{8})\s*$", log, re.M)
            rec = {"audio": hashlib.sha256(pcm).hexdigest(), "frames": len(pcm) // 4,
                   "midi_out": [m[1:] for m in mo], "midi_ms": [m[0] for m in mo],
                   "started": started[-1] if started else None,
                   "loud": max((abs(x) for x in struct.unpack(f"<{len(pcm) // 2}h", pcm)), default=0),
                   "overruns": (re.findall(r"(\d+) overruns", log) or ["?"])[-1]}
            return rec, pcm


def norm(name):
    return re.sub(r"[^A-Z0-9]", "", name.upper())


def compare(ref, now, pcm, ref_raw, adaptive=False):
    """-> (differences, notes: what moved within what is allowed)"""
    why, notes = [], []
    if now["midi_out"] != ref["midi_out"]:
        a, b = now["midi_out"], ref["midi_out"]
        i = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
        why.append(f"MIDI out {len(a)} messages, was {len(b)}; from the {i + 1}th: "
                   f"{' '.join(bytes(m).hex() for m in a[i:i + 3])}, was {' '.join(bytes(m).hex() for m in b[i:i + 3])}")
    if now["audio"] != ref["audio"]:
        msg = "audio differs"
        if ref_raw.exists():
            r = ref_raw.read_bytes()
            x = struct.unpack(f"<{len(pcm) // 2}h", pcm)
            y = struct.unpack(f"<{len(r) // 2}h", r)
            first = next((i for i, (p, q) in enumerate(zip(x, y)) if p != q), min(len(x), len(y)))
            big = max((abs(p - q) for p, q in zip(x, y)), default=0)
            msg += f" from {first / 2 / 44100:.3f} s, the largest difference {big}"
        (notes if adaptive and not why else why).append(msg)
    if now["midi_out"] == ref["midi_out"] and now["midi_ms"] != ref["midi_ms"]:
        d = [p - q for p, q in zip(now["midi_ms"], ref["midi_ms"])]
        (notes if max(map(abs, d)) <= MIDI_SLACK_MS else why).append(
            f"MIDI out moved {min(d):+d}..{max(d):+d} ms ({sum(1 for x in d if x)} of {len(d)})")
    return why, notes


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("cmd", choices=("record", "check", "list"))
    ap.add_argument("names", nargs="*")
    ap.add_argument("--board", choices=tuple(BOARDS), default="fm1")
    ap.add_argument("--extra", action="append", default=[], help="another synth's .dock (VARIA's)")
    ap.add_argument("--bin", help="another firmware image (the FM-1's; default build/fm1-dock_xip.bin)")
    ap.add_argument("--fwsc", help="another package (the SMK-37's; default build/fm1-dock-smk37.fwsc)")
    ap.add_argument("-j", type=int, default=max(1, (os.cpu_count() or 4) - 2))
    a = ap.parse_args()
    import dock
    if "FM1_ADC_QUIET" not in subprocess.run([str(dock.live()), "--help"], capture_output=True, text=True).stdout:
        raise SystemExit(f"{dock.live()} has no FM1_ADC_QUIET: point FM1_LIVE at an fm1-live of 2026-11-29 or later")
    bd = Board(a.board, a.bin, a.fwsc)
    all_ = bd.synths(a.extra)
    if a.cmd == "list":
        for n, how in all_.items():
            print(f"{n:12} {'built-in sine' if how is None else f'built-in, line {how}' if isinstance(how, int) else how}")
        return
    want = {norm(n) for n in a.names}
    todo = {n: h for n, h in all_.items() if not want or norm(n) in want}
    if want - {norm(n) for n in todo}:
        raise SystemExit(f"no such synth: {', '.join(sorted(want - {norm(n) for n in todo}))}")
    gold = json.loads(bd.gold.read_text()) if bd.gold.exists() else {}
    if a.cmd == "check":
        missing = [n for n in todo if n not in gold.get("synths", {})]
        if missing:
            raise SystemExit(f"no reference for {', '.join(missing)}: tests/golden.py record them first")
        if gold.get("session") != bd.keys or gold.get("usb", []) != bd.usb or gold.get("prelude", {}) != bd.prelude:
            raise SystemExit("the session changed since the reference was recorded: record again")
    (bd.work / "ref").mkdir(parents=True, exist_ok=True)
    bad = []
    with concurrent.futures.ThreadPoolExecutor(a.j) as ex:
        list(ex.map(bd.flash_for, [h for h in todo.values() if isinstance(h, Path)]))
        res = dict(zip(todo, ex.map(lambda nh: bd.play(*nh), todo.items())))
    for n, (rec, pcm) in res.items():
        raw = bd.work / "ref" / f"{norm(n)}.raw"
        note = f"{len(rec['midi_out']):3} MIDI out, peak {rec['loud']:5}, {rec['overruns']} overruns, started {rec['started']}"
        if a.cmd == "record":
            gold.setdefault("synths", {})[n] = rec
            raw.write_bytes(pcm)
            print(f"  rec  {n:12} {note}")
        else:
            why, moved = compare(gold["synths"][n], rec, pcm, raw, n in ADAPTIVE)
            if moved and not why:
                note = "; ".join(moved) + (f" [{ADAPTIVE[n]}]" if n in ADAPTIVE else "")
            print(f"  {'ok  ' if not why else 'DIFF'} {n:12} {'; '.join(why) or note}")
            if why:
                bad.append(n)
                (bd.work / "now").mkdir(exist_ok=True)
                (bd.work / "now" / f"{norm(n)}.raw").write_bytes(pcm)
    if a.cmd == "record":
        gold.update(session=bd.keys, usb=bd.usb, session_ms=bd.ms, prelude=bd.prelude)
        bd.gold.parent.mkdir(parents=True, exist_ok=True)
        bd.gold.write_text(json.dumps(gold, indent=1, sort_keys=True) + "\n")
        print(f"{len(res)} recorded into {bd.gold.relative_to(SRC)}")
    elif bad:
        print(f"{len(bad)} of {len(res)} differ ({', '.join(bad)}); their audio now: {(bd.work / 'now').relative_to(SRC)}/")
        sys.exit(1)
    else:
        print(f"all {len(res)} as recorded")


if __name__ == "__main__":
    main()
