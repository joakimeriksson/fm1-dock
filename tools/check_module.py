#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Is a module ready? One command for a person, an agent and CI (the module factory, Phase 0).

  tools/check_module.py NAME [NAME ...]        modules/NAME, each: build, sizes, boot in fm1-emu, notes sound
  tools/check_module.py --changed REF          the modules a diff against git REF touches (all of them when the
                                               module interface or modules/lib changed), then the same
  tools/check_module.py --list-changed REF     only print those names, one a line
  --no-emu      build and size only (no fm1-live)
  --markdown F  also append a summary in Markdown to F (CI: $GITHUB_STEP_SUMMARY)
  --out DIR     where reports go (default build/check): DIR/NAME/report.json, DIR/NAME/emu/{audio.wav,log.txt,...}

Exit 1 if any module fails a check. What runs today (the rest of the plan's levels come in later phases):

  1. builds and fits   tools/hbmod.py builds the .dock (it fails the build on RAM, .ram_text, relocation and ROM
                       address errors); the .dock must fit in a deploy file (272 KiB)
  2. runs              a synth is packed alone into the host's XIP image (tools/build.py --no-package --only: no
                       SDK), booted in fm1-live, picked, and played: a key on the panel, a MIDI note into the DIN
                       jack, a three-note MIDI chord. Each must sound; the host must load it and strike nothing; no
                       block may overrun; the worst block must stay under CPU_GATE % of the emulator's budget.
                       Effects, BLUETOOTH, BIG SCREEN and stages are built and sized only, until the host harness
                       (Phase 1) runs them.

The CPU gate is on the emulator's count. The real FM-1 costs 1.5-2x that (orrery, esq), so CPU_GATE = 50 %
keeps a module under ~100 % on the device at the worse ratio: until Phase 2 measures the ratio, a module that
passes is still untested on hardware. Modules already in the tree that are over the gate are listed in
tests/factory/cpu_baseline.json with their own worst %: for them the check is that they do not get worse.

FM1_LIVE points at fm1-live (default ~/work/fm1-emu/target/release/fm1-live); JIELI_TOOLCHAIN at the toolchain.
"""
import argparse
import json
import math
import os
import re
import struct
import subprocess
import sys
import time
import wave
from pathlib import Path

SRC = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SRC / "tools"))
import hbmod  # noqa: E402

CPU_GATE = 50.0                     # % of a block (BLOCK_TICKS) in fm1-emu, for a new module
BASELINE = SRC / "tests" / "factory" / "cpu_baseline.json"
SESSIONS = SRC / "tests" / "factory" / "sessions.json"     # a module's own session (a rhythm machine, ...)
DEPLOY_MAX = 272 * 1024             # one deploy file (hb_module.h, tools/hbdeploy.py)
NOT_PLAYED = hbmod.HB_F_FX | hbmod.HB_F_BLE | hbmod.HB_F_MIRROR | hbmod.HB_F_PROBE | getattr(hbmod, "HB_F_STAGE", 0)
EVERYTHING = ("firmware/dock/", "modules/lib/", "modules/module.ld", "modules/fx.ld", "tools/hbmod.py",
              "tools/build.py", "tools/check_module.py")   # a change here can break any module

# The session (ms; fm1-live's FM1_BENCH_KEYS, tools/dock.py): the picker opens and picks slot 1 (the module; the
# built-in sine is 0), then a panel key, a MIDI note, a MIDI chord. WINDOWS: where each must sound, in the WAV's
# seconds (the WAV starts when the audio does, ~0.2 s after boot, so the windows start late and end early).
PICK = "700:8,750:8^,900:e6:1,1100:8,1150:8^"
PLAY = ("1500:26@100,2300:26^,"                                 # key 12 (F4) on the panel, velocity 100
        "2600:m903c64,3400:m803c00,"                            # C4 into the DIN jack, channel 1
        "3800:m903c64,3810:m904064,3820:m904364,4600:m803c00,4610:m804000,4620:m804300")   # C E G
RUN_MS = 5600
WINDOWS = {"panel key": (1.5, 2.1), "MIDI note": (2.6, 3.2), "MIDI chord": (3.8, 4.4)}
READY_BY = 1300                     # ms: the module started (the host's log) by then, or the session waits for it
SOUNDS = 64                         # peak (of 32767) that counts as sounding


def shifted(keys, ms):
    """an FM1_BENCH_KEYS script, every event ms later"""
    return ",".join(f"{int(t) + ms}:{e}" for t, e in (k.split(":", 1) for k in keys.split(",") if k))


def git(*args):
    return subprocess.run(["git", *args], cwd=SRC, capture_output=True, text=True, check=True).stdout


def module_dirs():
    return sorted(d.name for d in (SRC / "modules").iterdir()
                  if d.is_dir() and d.name != "lib" and ((d / "module.cfg").exists() or any(d.glob("*.c"))))


def changed(ref):
    """the modules a diff against ref touches; all of them if the interface or the shared code changed"""
    base = git("merge-base", ref, "HEAD").strip()
    files = git("diff", "--name-only", base).splitlines() + git("ls-files", "--others", "--exclude-standard").splitlines()
    if any(f.startswith(EVERYTHING) for f in files):
        return module_dirs()
    every = set(module_dirs())
    return sorted({f.split("/")[1] for f in files if f.startswith("modules/") and f.count("/") >= 2} & every)


def run(cmd, log, env=None):
    t = time.monotonic()
    r = subprocess.run([str(c) for c in cmd], cwd=SRC, capture_output=True, text=True, env=env)
    log.write_text(r.stdout + r.stderr)
    return r, time.monotonic() - t


def why_failed(r, log):
    """the last line the failed command printed, and where the rest is"""
    lines = (r.stdout + r.stderr).strip().splitlines()
    return f"{lines[-1] if lines else f'exit {r.returncode}'} (see {shown(log)})"


def shown(p):
    p = Path(p)
    return p.relative_to(SRC) if p.is_relative_to(SRC) else p


def peak(frames, t0, t1):
    a, b = int(t0 * 44100) * 2, int(t1 * 44100) * 2
    return max((abs(x) for x in frames[a:b]), default=0)


class Report:
    def __init__(self, name, out):
        self.d = {"module": name, "checks": [], "ok": True}
        self.out = out

    def check(self, check, ok, why, **data):
        self.d["checks"].append({"check": check, "ok": bool(ok), "why": why, **data})
        self.d["ok"] &= bool(ok)
        print(f"  {'ok  ' if ok else 'FAIL'} {check}: {why}")
        return ok

    def save(self):
        (self.out / "report.json").write_text(json.dumps(self.d, indent=2) + "\n")


def check_module(name, out_root, emu=True, baseline=None):
    out = out_root / name
    out.mkdir(parents=True, exist_ok=True)
    rep = Report(name, out)
    print(f"{name}:")
    mdir = SRC / "modules" / name
    if not mdir.is_dir():
        rep.check("exists", False, f"no modules/{name}")
        rep.save()
        return rep.d

    # 1. builds and fits
    r, secs = run([sys.executable, SRC / "tools" / "hbmod.py", mdir], out / "build.log")
    dock = SRC / "build" / "modules" / f"{name}.dock"
    if not rep.check("build", r.returncode == 0 and dock.exists(),
                     f"tools/hbmod.py in {secs:.0f} s" if r.returncode == 0 else
                     why_failed(r, out / "build.log")):
        rep.save()
        return rep.d
    blob = dock.read_bytes()
    h, relocs, _ = hbmod.parse(blob)
    size = {"file": len(blob), "code": h["code_size"], "data": h["data_size"], "bss": h["bss_size"],
            "ram_text": h["rt_size"], "ram": h["data_size"] + h["bss_size"], "relocs": h["n_relocs"]}
    rep.d.update(name=h["name"], version=h["version"], flags=h["flags"], size=size)
    rep.check("fits", len(blob) <= DEPLOY_MAX,
              f"{len(blob) / 1024:.1f} KiB of {DEPLOY_MAX // 1024} KiB a deploy file; RAM {size['ram'] / 1024:.1f} KiB, "
              f".ram_text {size['ram_text']} B (hbmod checked their limits)")

    # 2. runs
    if h["flags"] & NOT_PLAYED:
        rep.d["emu"] = "skipped: not a synth (effects, BLUETOOTH, BIG SCREEN, stages wait for the Phase 1 host harness)"
        print(f"  skip emu: {rep.d['emu']}")
    elif not emu:
        rep.d["emu"] = "skipped: --no-emu"
    else:
        check_emu(name, h["name"], out, rep, baseline or {})
    rep.save()
    return rep.d


def check_emu(dirname, modname, out, rep, baseline):
    session = json.loads(SESSIONS.read_text()).get(dirname, {}) if SESSIONS.exists() else {}
    if session:
        rep.d["session"] = session.get("why", "its own (tests/factory/sessions.json)")
    r, secs = run([sys.executable, SRC / "tools" / "build.py", "--no-package", "--only", "--modules", dirname],
                  out / "host.log")
    if not rep.check("host image", r.returncode == 0,
                     f"the host with {modname} alone in slot 1, in {secs:.0f} s" if r.returncode == 0 else
                     why_failed(r, out / "host.log")):
        return
    emu = out / "emu"
    delay = int(session.get("delay_ms", 0))
    for attempt in range(2):            # a module that starts late (OBERVAVE: 2.4 s of init) is played again, later
        r, secs = run([sys.executable, SRC / "tools" / "dock.py", "emu", "--bin", SRC / "build" / "fm1-dock_xip.bin",
                       "--ms", RUN_MS + delay, "--keys", PICK + "," + shifted(session.get("play", PLAY), delay),
                       "--out", emu], out / "emu.log")
        if r.returncode or not (emu / "audio.wav").exists():
            break
        log = (emu / "log.txt").read_text(errors="replace")
        t = re.search(r"^(\d+) started 00000001$", log, re.M)
        late = int(t[1]) - READY_BY if t else 0
        if attempt or late <= delay:
            break
        delay = late + 200
    if not rep.check("boots", r.returncode == 0 and (emu / "audio.wav").exists(),
                     f"fm1-live, {RUN_MS + delay} ms in {secs:.1f} s: {shown(emu / 'audio.wav')}"
                     + (f"; played {delay} ms later, after the module started" if delay else "")
                     if r.returncode == 0 else why_failed(r, out / "emu.log")):
        return
    rep.d["delay_ms"] = delay
    m = re.search(r"active module (\d+); render: last \d+ ticks \([\d.]+ %\), worst (\d+) \(([\d.]+) %\), "
                  r"(\d+) overruns, (\d+) blocks", log)
    started = re.search(rf"^\d+ started 00000001\n\d+ {re.escape(modname)}$", log, re.M)
    if not rep.check("loads", bool(m and m[1] == "1" and started),
                     f"the host picked {modname} (slot 1)" if m and m[1] == "1" else
                     f"the host did not run {modname}: {log.strip().splitlines()[-4:]}"):
        return
    worst, overruns, blocks = float(m[3]), int(m[4]), int(m[5])
    rep.d["cpu"] = {"worst_ticks": int(m[2]), "worst_pct": worst, "overruns": overruns, "blocks": blocks,
                    "gate_pct": CPU_GATE, "ratio_assumed": "1.5-2x on the FM-1 (unmeasured)"}
    strikes = re.search(r"strikes: (.*)", log)
    rep.check("no strikes", strikes and strikes[1].strip() == "none",
              f"strikes: {strikes[1].strip() if strikes else '(no line in the log)'}")
    rep.check("no overruns", overruns == 0, f"{overruns} of {blocks} blocks late")
    base = baseline.get(dirname)
    if base is None:
        rep.check("cpu", worst <= CPU_GATE, f"worst block {worst:.1f} % in fm1-emu (gate {CPU_GATE:.0f} %; "
                  f"~{worst * 1.5:.0f}-{worst * 2:.0f} % on an FM-1, unmeasured)")
    else:
        rep.check("cpu", worst <= base + 1.0, f"worst block {worst:.1f} % in fm1-emu; its baseline {base:.1f} % "
                  f"(over the {CPU_GATE:.0f} % gate before the factory: it may not get worse)")
    w = wave.open(str(emu / "audio.wav"))
    d = w.readframes(w.getnframes())
    frames = struct.unpack(f"<{len(d) // 2}h", d)
    levels = {}
    for what, (t0, t1) in WINDOWS.items():
        p = peak(frames, t0 + delay / 1000, t1 + delay / 1000)
        levels[what] = p
        rep.check(f"sounds: {what}", p >= SOUNDS, f"peak {p} ({20 * math.log10(max(p, 1) / 32767):.1f} dBFS)"
                  f" at {t0 + delay / 1000:.1f}-{t1 + delay / 1000:.1f} s")
    rep.d["levels"] = levels


def markdown(results):
    """the run's summary: a line per module, and every failed check"""
    out = ["## Module check", "", "| Module | Result | Deploy file | RAM | Worst block (emu) | Peak |",
           "| --- | --- | --- | --- | --- | --- |"]
    for r in results:
        sz, cpu = r.get("size", {}), r.get("cpu", {})
        peak_ = max(r.get("levels", {}).values(), default=None)
        out.append(f"| {r.get('name', r['module'])} (`modules/{r['module']}`) | {'ready' if r['ok'] else '**FAIL**'} | "
                   + (f"{sz['file'] / 1024:.1f} KiB | {sz['ram'] / 1024:.1f} KiB | " if sz else "– | – | ")
                   + (f"{cpu['worst_pct']:.1f} % | " if cpu else ("build only | " if r.get('emu') else "– | "))
                   + (f"{20 * math.log10(max(peak_, 1) / 32767):.1f} dBFS |" if peak_ is not None else "– |"))
    fails = [(r["module"], c) for r in results for c in r["checks"] if not c["ok"]]
    if fails:
        out += ["", "### Failed checks", ""] + [f"- `{m}` {c['check']}: {c['why']}" for m, c in fails]
    out += ["", f"CPU gate {CPU_GATE:.0f} % of a block in fm1-emu; the FM-1 costs an unmeasured 1.5-2x that. "
            "Every module stays untested until it plays on a real FM-1.", ""]
    return "\n".join(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("names", nargs="*", help="modules/<NAME> directories")
    ap.add_argument("--changed", metavar="REF", help="the modules a diff against REF touches")
    ap.add_argument("--list-changed", metavar="REF", help="print the modules a diff against REF touches, and stop")
    ap.add_argument("--no-emu", action="store_true")
    ap.add_argument("--out", type=Path, default=SRC / "build" / "check")
    ap.add_argument("--markdown", type=Path, help="append a Markdown summary to this file")
    a = ap.parse_args()
    if a.list_changed:
        print("\n".join(changed(a.list_changed)))
        return
    names = a.names + (changed(a.changed) if a.changed else [])
    if not names:
        if a.changed:
            print("check_module: no module changed")
            return
        raise SystemExit("check_module: no modules (name some, or --changed REF)")
    baseline = json.loads(BASELINE.read_text()) if BASELINE.exists() else {}
    baseline = {k: v for k, v in baseline.items() if not k.startswith("_")}
    results = [check_module(n, a.out.resolve(), emu=not a.no_emu, baseline=baseline) for n in dict.fromkeys(names)]
    a.out.mkdir(parents=True, exist_ok=True)
    (a.out / "summary.json").write_text(json.dumps(results, indent=2) + "\n")
    bad = [r["module"] for r in results if not r["ok"]]
    if a.markdown:
        with open(a.markdown, "a") as f:
            f.write(markdown(results))
    print(f"\n{len(results) - len(bad)} of {len(results)} modules ready" + (f"; failed: {', '.join(bad)}" if bad else ""))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
