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
  2-3. on this computer sdk/host/hb_host_sim.c runs the synth's own sources under ASan and UBSan on
                       sdk/scripts/behaviour.txt: no memory error, no NaN reaching an int, nothing beyond 4x full scale,
                       nothing written past the block; a note sounds and stops after its note off, a chord sounds,
                       sixteen notes steal voices and all stop, a note held by CC64 stops when it comes up. Ignoring
                       CC64 or CC123 (the host leaves both to the module) and headroom over full scale are warnings.
  2. in fm1-emu        a synth is packed alone into the host's XIP image (tools/build.py --no-package --only: no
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
import hbsim  # noqa: E402

CPU_GATE = 50.0                     # % of a block (BLOCK_TICKS) in fm1-emu, for a new module
BASELINE = SRC / "tests" / "factory" / "cpu_baseline.json"
SESSIONS = SRC / "tests" / "factory" / "sessions.json"     # a module's own session (a rhythm machine, ...)
DEPLOY_MAX = 272 * 1024             # one deploy file (hb_module.h, tools/hbdeploy.py)
NOT_PLAYED = hbmod.HB_F_FX | hbmod.HB_F_BLE | hbmod.HB_F_MIRROR | hbmod.HB_F_PROBE | getattr(hbmod, "HB_F_STAGE", 0)
EVERYTHING = ("firmware/dock/", "modules/lib/", "modules/module.ld", "modules/fx.ld", "tools/hbmod.py",
              "tools/build.py", "tools/check_module.py", "tools/hbsim.py", "sdk/")   # a change here can break any module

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

    def check(self, check, ok, why, warn=False, **data):
        """warn: a failure is reported but does not fail the module (a behaviour the host leaves to it)"""
        self.d["checks"].append({"check": check, "ok": bool(ok), "why": why, **({"warn": True} if warn else {}), **data})
        if not warn:
            self.d["ok"] &= bool(ok)
        print(f"  {'ok  ' if ok else 'warn' if warn else 'FAIL'} {check}: {why}")
        return ok

    def save(self):
        (self.out / "report.json").write_text(json.dumps(self.d, indent=2) + "\n")


def module_dir(name):
    """modules/NAME, or a directory given as a path (a module outside modules/: tests/factory/broken/nan)"""
    return Path(name).resolve() if "/" in name else SRC / "modules" / name


def check_module(name, out_root, emu=True, baseline=None):
    mdir = module_dir(name)
    name = mdir.name
    out = out_root / name
    out.mkdir(parents=True, exist_ok=True)
    rep = Report(name, out)
    print(f"{name}:")
    if not mdir.is_dir():
        rep.check("exists", False, f"no module directory {shown(mdir)}")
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

    session = json.loads(SESSIONS.read_text()).get(name, {}) if SESSIONS.exists() else {}
    # 2 and 3. runs safely and behaves, on this computer (sdk/host/hb_host_sim.c)
    if h["flags"] & NOT_PLAYED:
        rep.d["sim"] = "skipped: not a synth (effects run through tests/fx_host.c, not yet here)"
    elif hbmod.read_cfg(mdir).get("parts"):
        rep.d["sim"] = "skipped: a pack (its parts are checked as their own modules)"
    else:
        check_sim(mdir, out, rep, session)

    # 2. runs, in fm1-emu
    if h["flags"] & NOT_PLAYED:
        rep.d["emu"] = "skipped: not a synth (effects, BLUETOOTH, BIG SCREEN, stages wait for the Phase 1 host harness)"
        print(f"  skip emu: {rep.d['emu']}")
    elif not emu:
        rep.d["emu"] = "skipped: --no-emu"
    else:
        check_emu(name if mdir.parent == SRC / "modules" else str(mdir), h["name"], out, rep, baseline or {})
    rep.save()
    return rep.d


def levels(wav, windows):
    """{name: (peak, rms)} of the WAV's samples in each (t0, t1) window, in seconds"""
    w = wave.open(str(wav))
    d = w.readframes(w.getnframes())
    x = struct.unpack(f"<{len(d) // 2}h", d)
    out = {}
    for name, (t0, t1) in windows.items():
        seg = x[int(t0 * 44100) * 2:int(t1 * 44100) * 2] or (0,)
        out[name] = (max(abs(v) for v in seg), math.sqrt(sum(v * v for v in seg) / len(seg)))
    return out


def ac_rms(x, a, b):
    """rms of the left channel's samples a..b (frames) with their mean taken out, and the mean"""
    seg = x[2 * a:2 * b:2] or (0,)
    mean = sum(seg) / len(seg)
    return math.sqrt(sum((v - mean) ** 2 for v in seg) / len(seg)), mean


def stops(wav, end_s):
    """does the sound stop by end_s: (ok, why, dc). Quiet, or a tail still falling at TAIL_DB_PER_S; a level that
    holds is a stuck note"""
    w = wave.open(str(wav))
    d = w.readframes(w.getnframes())
    x = struct.unpack(f"<{len(d) // 2}h", d)
    f = lambda t: int(t * 44100)
    last, dc = ac_rms(x, f(end_s - 0.5), f(end_s))
    earlier, _ = ac_rms(x, f(end_s - 2.5), f(end_s - 2.0))
    lv, ev = dbfs(last), dbfs(earlier)
    if lv <= QUIET_DBFS:
        return True, f"{lv:.1f} dBFS", dc
    rate = (ev - lv) / 2.0
    if rate >= TAIL_DB_PER_S:
        return True, f"{lv:.1f} dBFS and falling {rate:.0f} dB/s (a tail)", dc
    return False, f"{lv:.1f} dBFS, holding ({rate:+.0f} dB/s)", dc


def dbfs(v):
    return 20 * math.log10(max(v, 0.5) / 32767)


QUIET_DBFS = -60.0                  # AC rms (DC removed) of the last 0.5 s of a let-go phase: quiet
TAIL_DB_PER_S = 3.0                 # or still falling this fast over its last 2 s: a tail (reverb, delay), not a stuck note
DC_DBFS = -50.0                     # a DC offset over this in the last 0.5 s is a warning
UB_FAILS = {"nan-or-overflow-to-int", "out-of-bounds", "null", "division", "misaligned", "other"}


def check_sim(mdir, out, rep, session):
    r = hbsim.run(mdir, out=out / "sim", packs=session.get("packs", ()))
    if not rep.check("sim build", r["built"], "the module's sources with sdk/host/hb_host_sim.c, ASan and UBSan"
                     if r["built"] else f"does not build on this computer (see {r['log']})"):
        return
    st = r.get("stats") or {}
    findings = hbsim.sanitizer_findings(r["sanitizer"])
    asan = [f for f in findings if f[0].startswith("asan")]
    rep.check("sim runs", r["ran"] and r["rc"] == 0 and not asan and st.get("init", 1) == 0,
              "the behaviour script to its end" if r["ran"] and r["rc"] == 0 and not asan and st.get("init") == 0 else
              f"{asan[0][0]} in {asan[0][1]}: {asan[0][2]}" if asan else
              f"init() returned {st['init']}" if st.get("init") else f"stopped (exit {r['rc']}; see {r['log']})")
    ub = [f for f in findings if f[0].startswith("ubsan")]
    bad = [f for f in ub if f[0].split()[1] in UB_FAILS]
    rep.check("undefined behaviour", not bad, "none that changes the sound" if not bad else
              "; ".join(f"{k.split()[1]} at {w}: {t}" for k, w, t in bad[:3]) + (f" (+{len(bad) - 3})" if len(bad) > 3 else ""))
    soft = [f for f in ub if f[0].split()[1] not in UB_FAILS]
    if soft:
        rep.check("undefined behaviour (fixed point)", False, "; ".join(f"{k.split()[1]} at {w}" for k, w, _ in soft[:3])
                  + (f" (+{len(soft) - 3})" if len(soft) > 3 else "") + ": wraps on the chip as on this computer, "
                  "but a compiler may assume it never happens", warn=True)
    rep.d["sanitizer"] = [{"kind": k, "where": w, "text": t} for k, w, t in findings]
    phases = {p["name"]: p for p in st.get("phases", [])}
    if not phases:
        return
    wild = [p for p in phases.values() if p["wild"]]
    rep.check("range", not wild, "nothing beyond 4x full scale" if not wild else
              f"{wild[0]['wild']} samples beyond 4x full scale (an overflow or garbage), first at "
              f"{wild[0]['first_wild_ms']} ms in '{wild[0]['name']}'")
    guard = [p for p in phases.values() if p["guard"]]
    rep.check("render stays in its buffer", not guard, "nothing written past n frames" if not guard else
              f"render() wrote past its 256 frames, first at {guard[0]['first_guard_ms']} ms in '{guard[0]['name']}'")
    over = [p for p in phases.values() if p["clip"]]
    if over:
        rep.check("headroom", False, ", ".join(f"'{p['name']}' {dbfs(p['peak']):+.1f} dBFS" for p in over)
                  + " before MASTER (the host scales and clamps after; tests/level_test.py judges real clipping)", warn=True)
    if session.get("sim") == "safety":
        rep.d["sim_behaviour"] = "skipped: " + session.get("why", "its own session")
        return
    win = lambda n, a, b: (phases[n]["start_ms"] / 1000 + a, phases[n]["start_ms"] / 1000 + b)
    tail = lambda n: (phases[n]["end_ms"] / 1000 - 0.5, phases[n]["end_ms"] / 1000)
    lv = levels(r["wav"], {"note": win("note", 0.1, 0.9), "release": tail("release"),
                           "sustained": win("sustained", 0.3, 0.9), "sustain_release": tail("sustain_release"),
                           "chord8": win("chord8", 0.1, 1.9), "all_off": tail("all_off"),
                           "steal": win("steal", 0.4, 1.9), "steal_release": tail("steal_release")})
    rep.d["sim_levels"] = {k: {"peak_dbfs": round(dbfs(p), 1), "rms_dbfs": round(dbfs(q), 1)} for k, (p, q) in lv.items()}
    sounds = lambda k: lv[k][0] >= SOUNDS
    rep.check("a note sounds", sounds("note"), f"MIDI C4: peak {dbfs(lv['note'][0]):.1f} dBFS")
    end = lambda n: phases[n]["end_ms"] / 1000
    dcs = []

    def let_go(check, phase, after, stuck):
        ok, why, dc = stops(r["wav"], end(phase))
        dcs.append(dc)
        rep.check(check, ok, f"{why}, 3.5-4 s after {after}" + ("" if ok else f": {stuck}"))
    let_go("silent after release", "release", "the note off", "a stuck note")
    rep.check("sustain holds", sounds("sustained"), f"{dbfs(lv['sustained'][0]):.1f} dBFS with CC64 down after the "
              "note off" + ("" if sounds("sustained") else ": CC64 ignored"), warn=True)
    let_go("silent after sustain", "sustain_release", "CC64 up", "a note stuck under the pedal")
    rep.check("a chord sounds", sounds("chord8"), f"eight notes: peak {dbfs(lv['chord8'][0]):.1f} dBFS")
    ok, why, dc = stops(r["wav"], end("all_off"))
    rep.check("all notes off", ok, f"{why}, 3.5-4 s after CC123" + ("" if ok else
              ": CC123 ignored (the host leaves it to the module)"), warn=True)
    rep.check("voice stealing", sounds("steal"), f"sixteen notes held: peak {dbfs(lv['steal'][0]):.1f} dBFS")
    let_go("silent after stealing", "steal_release", "all sixteen let go", "a voice stuck after stealing")
    worst_dc = max(dcs, key=abs)
    if dbfs(abs(worst_dc)) > DC_DBFS:
        rep.check("DC offset", False, f"{worst_dc:+.0f} ({dbfs(abs(worst_dc)):.1f} dBFS) when silent: the host's "
                  "output and the next effect get it too", warn=True)


def check_emu(dirname, modname, out, rep, baseline):
    session = json.loads(SESSIONS.read_text()).get(Path(dirname).name, {}) if SESSIONS.exists() else {}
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
    base = baseline.get(Path(dirname).name) if "/" not in dirname else None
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
    ap.add_argument("names", nargs="*", help="modules/<NAME>, or a module directory's path")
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
