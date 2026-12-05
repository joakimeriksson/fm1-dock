#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""A module on this computer: sdk/host/hb_host_sim.c and the module's own sources, built with ASan and UBSan, and
run on a script (the module factory's level 2 and 3; tools/check_module.py).

  tools/hbsim.py modules/NAME [SCRIPT] [--out DIR]    -> DIR/sim.wav, DIR/sim.json, DIR/sanitizer.txt

SCRIPT defaults to sdk/scripts/behaviour.txt. The module's files come from its module.cfg as tools/hbmod.py reads
them (sources, includes, per-file cflags, a pack's parts); of its cflags only what means the same on this computer
is kept (-D, -U, -I, -std, -include): -mcpu=r3, -O2 and the like are the chip's. It builds and runs on Linux:
modules put code in ELF sections (.ram_text.fm6), which a Mac's linker refuses, so on a Mac both run in Docker
(HBSIM_IMAGE, default gcc:14), the tree mounted at its own path. The sanitizers' reports go to sanitizer.txt;
ASan stops the run at the first error, UBSan reports each place once and goes on; the module's own log lines are
in sim.err."""
import argparse
import json
import os
import platform
import re
import shlex
import subprocess
import sys
from pathlib import Path

SRC = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SRC / "tools"))
import hbmod  # noqa: E402

HARNESS = SRC / "sdk" / "host" / "hb_host_sim.c"
SCRIPT = SRC / "sdk" / "scripts" / "behaviour.txt"
IMAGE = os.environ.get("HBSIM_IMAGE", "gcc:14")
SAN = ["-fsanitize=address,undefined,float-cast-overflow", "-fno-omit-frame-pointer", "-fno-sanitize-recover=address"]
COMMON = ["-g", "-O1", "-w", "-Wno-error=implicit-function-declaration", "-Wno-error=int-conversion",
          "-Wno-error=incompatible-pointer-types",          # (gcc 14 made these errors; the chip's clang 4 warns)
          "-DHB_DESC=const hb_module_t hb_module", "-DHB_SIM=1",
          f"-I{SRC / 'firmware/dock'}", f"-I{SRC / 'firmware/gen'}", f"-I{SRC / 'modules/lib'}"]
KEEP = re.compile(r"^(-D|-U|-I|-std=|-include|-nostdinc\+\+|-fno-exceptions|-fno-rtti|-fno-threadsafe-statics)$|^(-D|-U|-I|-std=)")


def portable(flags):
    """the flags that mean the same here; -include and -I may come as two words"""
    out, it = [], iter(flags)
    for f in it:
        if f in ("-include", "-I", "-D"):
            out += [f, next(it, "")]
        elif KEEP.match(f):
            out.append(f)
    return out


def sources(d):
    """[(file, flags)] for the module in d, and the link flags"""
    d = Path(d).resolve()
    cfg = hbmod.read_cfg(d)
    srcs = sorted([*d.glob("*.c"), *d.glob("*.cc")]) + [(d / s).resolve() for s in cfg["sources"].split()]
    flags = [f"-I{d}", *[f"-I{(d / i).resolve()}" for i in cfg["includes"].split()], f"-I{SRC / 'probes'}",
             *portable(cfg["cflags"].split())]
    own = {(d / k.split(None, 1)[1]).resolve(): portable(v.split()) for k, v in cfg.items() if k.startswith("cflags ")}
    if cfg.get("parts"):
        raise SystemExit(f"hbsim: {d.name} is a pack (parts =): not run here yet")
    cxx = portable(cfg["cxxflags"].split())
    return [(s, [*flags, *own.get(s, []), *(cxx if s.suffix == ".cc" else [])]) for s in srcs], cfg


def script_for(d, out, script, timeout=600):
    """the shell lines that build the sim into out/sim and run it on script"""
    files, cfg = sources(d)
    objs, lines = [], ["set -e", f"cd {shlex.quote(str(SRC))}"]
    for i, (s, fl) in enumerate([(HARNESS, [])] + files):
        o = out / "obj" / f"{i:03d}_{s.stem}.o"
        objs.append(o)
        cc = "g++ -std=gnu++17" if s.suffix == ".cc" else "gcc -std=gnu11"
        lines.append(f"{cc} {' '.join(map(shlex.quote, [*COMMON, *SAN, *fl, '-c', str(s), '-o', str(o)]))}")
    any_cc = any(s.suffix == ".cc" for s, _ in files)
    lines.append(f"{'g++' if any_cc else 'gcc'} {' '.join(SAN)} -rdynamic {' '.join(shlex.quote(str(o)) for o in objs)} "
                 f"-lm -o {shlex.quote(str(out / 'sim'))}")
    return lines, cfg


def pack_files(packs, out):
    """HB_SIM_PACKS for the harness: each pack's data (the image of its .dock, as the FM-1 reads it in place from
    flash) in out/, by the pack's name"""
    env = []
    for p in packs:
        h, _, image = hbmod.parse((SRC / p).read_bytes())
        f = out / f"pack_{h['name']}.bin"
        f.write_bytes(image[:h["code_size"]])
        env.append(f"{h['name']}={f}")
    return ",".join(env)


def run(d, script=SCRIPT, out=None, timeout=600, packs=()):
    """build and run; {"built": bool, "ran": bool, "rc", "stats", "wav", "sanitizer": [lines], "log"}. packs: .dock
    data packs (paths from the tree) the module finds by name (hb_host_t.pack_find)"""
    d = Path(d).resolve()
    out = Path(out or SRC / "build" / "hbsim" / d.name).resolve()
    (out / "obj").mkdir(parents=True, exist_ok=True)
    for f in ("sim.wav", "sim.json", "sanitizer.txt", "sim.err"):
        (out / f).unlink(missing_ok=True)
    lines, cfg = script_for(d, out, script, timeout)
    build = "\n".join(lines) + "\necho HBSIM_BUILT\n"
    env = (f"HB_SIM_PACKS={shlex.quote(pack_files(packs, out))} " if packs else "") + "ASAN_OPTIONS=detect_leaks=0:abort_on_error=0:log_path=" + shlex.quote(str(out / "asan")) + \
          " UBSAN_OPTIONS=print_stacktrace=1:log_path=" + shlex.quote(str(out / "ubsan"))
    runline = f"cd {shlex.quote(str(out))} && rm -f asan.* ubsan.* && {env} timeout -s KILL {timeout - 30} ./sim sim {shlex.quote(str(Path(script).resolve()))} 2> sim.err"
    sh = build + runline + "; echo HBSIM_RC=$?\n"
    (out / "run.sh").write_text(sh)
    if platform.system() == "Linux":
        cmd = ["sh", str(out / "run.sh")]
    else:
        cmd = ["docker", "run", "--rm", "-v", f"{SRC}:{SRC}", IMAGE, "sh", str(out / "run.sh")]
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        log = r.stdout + r.stderr
    except subprocess.TimeoutExpired as e:
        log = (e.stdout or b"").decode(errors="replace") + f"\nhbsim: timed out after {timeout} s"
    (out / "hbsim.log").write_text(log)
    res = {"built": "HBSIM_BUILT" in log, "ran": False, "rc": None, "log": shown(out / "hbsim.log"),
           "wav": out / "sim.wav", "sanitizer": []}
    m = re.search(r"HBSIM_RC=(\d+)", log)
    if m:
        res.update(ran=True, rc=int(m[1]))
    san = []
    for f in sorted(out.glob("asan.*")) + sorted(out.glob("ubsan.*")):
        san += f.read_text(errors="replace").splitlines()
        f.unlink()
    if (out / "sim.err").exists():          # (gcc's UBSan writes to stderr whatever log_path says)
        san += [ln for ln in (out / "sim.err").read_text(errors="replace").splitlines()
                if not ln.startswith(("log: ", "init failed"))]
    (out / "sanitizer.txt").write_text("\n".join(san) + ("\n" if san else ""))
    res["sanitizer"] = san
    if (out / "sim.json").exists():
        res["stats"] = json.loads((out / "sim.json").read_text())
    return res


def shown(p):
    p = Path(p)
    return str(p.relative_to(SRC)) if p.is_relative_to(SRC) else str(p)


def sanitizer_findings(lines):
    """[(kind, where, text)]: one per distinct report. ASan: 'ERROR: AddressSanitizer: KIND'; UBSan:
    'file:line:col: runtime error: TEXT'"""
    out, seen = [], set()
    for ln in lines:
        m = re.search(r"ERROR: AddressSanitizer: ([\w-]+)", ln)
        if m:
            where = next((re.sub(r"^.*? in ", "", l2).strip() for l2 in lines if re.match(r"\s*#[01] ", l2)
                          and "hb_host_sim" not in l2 and "asan" not in l2.lower()), "")
            key = ("asan", m[1])
            if key not in seen:
                seen.add(key)
                out.append(("asan " + m[1], where, ln.strip()))
            continue
        m = re.search(r"([^\s:]+:\d+:\d+): runtime error: (.*)", ln)
        if m:
            key = ("ubsan", m[1])
            if key not in seen:
                seen.add(key)
                out.append(("ubsan " + ubsan_kind(m[2]), shown(m[1].split(":")[0]) + ":" + ":".join(m[1].split(":")[1:]),
                            m[2].strip()))
    return out


def ubsan_kind(text):
    for k, pat in (("nan-or-overflow-to-int", r"is outside the range of representable values"),
                   ("shift", r"shift"), ("signed-overflow", r"signed integer overflow"),
                   ("out-of-bounds", r"out of bounds|index .* out of"), ("misaligned", r"misaligned"),
                   ("null", r"null pointer"), ("division", r"division")):
        if re.search(pat, text):
            return k
    return "other"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("module")
    ap.add_argument("script", nargs="?", default=str(SCRIPT))
    ap.add_argument("--out")
    a = ap.parse_args()
    r = run(a.module, a.script, a.out)
    print(json.dumps({k: v for k, v in r.items() if k not in ("sanitizer", "wav")}, indent=2, default=str))
    for f in sanitizer_findings(r["sanitizer"]):
        print("  ", *f)
    sys.exit(0 if r["ran"] and r["rc"] == 0 and not r["sanitizer"] else 1)


if __name__ == "__main__":
    main()
