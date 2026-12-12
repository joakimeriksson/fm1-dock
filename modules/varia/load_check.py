#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""VARIA's load, patch by patch, in fm1-live: a set of .vap files goes into the banks (one pack), then each patch
plays a chord of as many keys as its voice limit, struck three times and held. What it reads: the dock's own figures
(render: core 0's block, worst and last; the second core's job, worst and last; overruns) from the RAM, and how fast
the Mac emulated it (fm1-live --bench, from the first chord on: its real-time factor).
    modules/varia/load_check.py SETDIR [--out DIR] [--only 0,5,9] [--jobs 6] [--strict] [--units 16]
SETDIR: .vap files (sorted by name: the banks' order). S: the voices sounding at the end (VARIA's voices_pub). --keys N: N keys for every patch, the module's own limit
deciding how many sound (a module that measures its voices' cost). --strict: FM1_STRICT=1 (each instruction its cycles; slow).
--units: the voice budget the limit is computed with (as varia_module.c's patch_cost / VA_UNITS)."""
import argparse
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE / "tools"))
sys.path.insert(0, str(ROOT / "tools"))
import vapz  # noqa: E402
import dock  # noqa: E402

LIVE = Path(os.environ.get("FM1_LIVE", shutil.which("fm1-live") or "fm1-live"))   # fm1-emu's fm1-live
N_OWN = 9
V = vapz.V
CI = {k: i for i, k in enumerate(V.COMMON)}
PI = {k: i for i, k in enumerate(V.PARTIAL)}


def patch_info(vap):
    """the decoded fields and what the module makes of them: its weight, its limit, what it has"""
    _, f = vapz.fields(vap)
    c, parts = f[:vapz.NC], [f[vapz.NC + i * vapz.NP: vapz.NC + (i + 1) * vapz.NP] for i in range(4)]
    inc = [p for p in parts if p[PI["INCL"]]]
    uni = max(2, min(8, c[CI["UNISON_SIZE"]])) if c[CI["UNISON_SW"]] else 1
    tags = []
    if any(p[PI["OSC_KIND"]] == 1 for p in inc): tags.append("SSAW")
    if uni > 1: tags.append(f"UNI{uni}")
    tags.append(f"{len(inc)}P")
    if any(p[PI["FMODE"]] == 0 and p[PI["POLES"]] == 4 for p in inc): tags.append("SVF24")
    elif any(p[PI["FMODE"]] == 0 for p in inc): tags.append("SVF")
    if any(p[PI["EQ_SW"]] for p in inc): tags.append("EQ")
    if any(any(p[PI[f"MX{m}_SRC"]] for m in range(1, 5)) for p in inc): tags.append("MX")
    if c[CI["PAIR12"]] in (3, 4) or c[CI["PAIR34"]] in (3, 4): tags.append("XMOD")
    if c[CI["PAIR12"]] == 1 or c[CI["PAIR34"]] == 1: tags.append("SYNC")
    if c[CI["PAIR12"]] == 2 or c[CI["PAIR34"]] == 2: tags.append("RING")
    if 0 < f[vapz.NF_VAZ] < len(V.MFX_TYPES): tags.append(V.MFX_TYPES[f[vapz.NF_VAZ]][0])
    if any(p[PI["OSC_KIND"]] == 2 for p in inc) or c[CI["ANALOG_FEEL"]] or any(
            p[PI["LFO1_FORM"]] == 8 or p[PI["LFO2_FORM"]] == 8 for p in inc): tags.append("RAND")
    return dict(name=vap[4:20].decode("ascii", "replace").strip(), f=f, mono=c[CI["MONO"]], uni=uni, inc=inc,
                tags=" ".join(tags))


def flash_with(setdir, flash, fwsc):
    """the set into the banks of a fresh flash (send.py's pack, through the emulated DIN jack), by the package tested"""
    r = subprocess.run([sys.executable, str(HERE / "send.py"), str(setdir), "--emu", "--no-note", "--flash", str(flash),
                        "--fwsc", str(fwsc)],
                       capture_output=True, text=True)
    if r.returncode:
        raise SystemExit(r.stdout + r.stderr)


def stats(log):
    m = re.search(r"render: last (\d+) ticks \(([\d.]+) %\), worst (\d+) \(([\d.]+) %\), (\d+) overruns", log)
    j = re.search(r"a job: last (\d+) ticks \(([\d.]+) %\), worst (\d+) \(([\d.]+) %\)", log)
    return dict(c0_last=float(m.group(2)), c0_worst=float(m.group(4)), overruns=int(m.group(5)),
                c1_last=float(j.group(2)) if j else 0.0, c1_worst=float(j.group(4)) if j else 0.0,
                stopped="too slow" in log)


MHZ = 0                                         # --mhz: the chip's clock (fm1-live's 240 by default; a unit runs 360)
MIDI = False                                    # --midi: the chords over MIDI (the DIN jack), not the panel's keys


def one(p, info, flash, fwsc, strict, units_fn):
    n = units_fn(info)
    keys = [f"4000:e0:{N_OWN + p}"]
    for t0, t1 in ((7000, 7800), (8000, 8800), (9000, None)):
        if MIDI:
            keys += [f"{t0 + k}:m90{48 + 2 * k:02x}64" for k in range(n)]
            if t1:
                keys += [f"{t1 + k}:m80{48 + 2 * k:02x}00" for k in range(n)]
            continue
        keys += [f"{t0}:{14 + 2 * k}" for k in range(n)]
        if t1:
            keys += [f"{t1}:{14 + 2 * k}^" for k in range(n)]
    with tempfile.TemporaryDirectory() as wd:
        fl = Path(wd) / "flash.bin"
        shutil.copy(flash, fl)
        (Path(wd) / "work").mkdir()
        env = dict(os.environ, FM1_BENCH_KEYS=",".join(keys), FM1_BENCH_JSON=str(Path(wd) / "b.json"),
                   FM1_DUMPRAM=str(Path(wd) / "ram.bin"), FM1_WARMUP_MS="7000")
        if strict:
            env["FM1_STRICT"] = "1"
        r = subprocess.run([str(LIVE), "--fwsc", str(fwsc), "--bench", "11500", "--flash", str(fl), "--midi", "none",
                            *(["--mhz", str(MHZ)] if MHZ else [])],
                           cwd=wd, capture_output=True, text=True, env=env)
        if r.returncode:
            return dict(err=(r.stdout + r.stderr)[-400:])
        ram = (Path(wd) / "ram.bin").read_bytes()
        log = dock.read_log(ram)
        b = json.loads((Path(wd) / "b.json").read_text())
    s = stats(log)
    s.update(voices=n, mac=b.get("steadyRealtime", b["realtime"]), log=log[-1500:], sounding=sym(ram, "voices_pub"))
    return s


def sym(ram, name):
    """a word of VARIA's statics at the run's end (build/modules/varia/module.syms: its address); None: not there"""
    f = ROOT / "build/modules/varia/module.syms"
    m = re.search(rf"^([0-9a-f]{{8}}) .*\s{name}$", f.read_text(), re.M) if f.exists() else None
    if not m:
        return None
    at = int(m.group(1), 16) - 0x01C00000
    return int.from_bytes(ram[at:at + 4], "little")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("setdir")
    ap.add_argument("--out", default=str(ROOT / "build/varia-load"))
    ap.add_argument("--only")
    ap.add_argument("--jobs", type=int, default=6)
    ap.add_argument("--strict", action="store_true")
    ap.add_argument("--units", type=float, default=16.0)
    ap.add_argument("--keys", type=int, default=0, help="this many keys for every patch (the module limits the voices)")
    ap.add_argument("--cost", default="flat", help="flat (the partials, a SuperSAW twice) or cost (patch_cost's)")
    ap.add_argument("--fwsc", default=str(ROOT / "build/fm1-dock.fwsc"))
    ap.add_argument("--midi", action="store_true", help="the chords over MIDI, not the panel's keys")
    ap.add_argument("--mhz", type=int, default=0, help="the chip's clock in fm1-live (a unit runs 360)")
    a = ap.parse_args()
    global MIDI
    MIDI = a.midi
    global MHZ
    MHZ = a.mhz
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    vaps = [p.read_bytes() for p in sorted(Path(a.setdir).glob("*.vap"))]
    infos = [patch_info(v) for v in vaps]
    flash = out / "flash.bin"
    flash_with(a.setdir, flash, a.fwsc)

    def units(info):
        if a.keys:
            return a.keys
        if info["mono"]:
            return 1
        if a.cost == "flat":
            w = sum(2 if p[PI["OSC_KIND"]] == 1 else 1 for p in info["inc"]) * info["uni"]
            return max(1, min(12, int(a.units // max(w, 1))))
        return max(1, min(12, int(a.units / max(patch_cost(info), 0.01))))
    sel = [int(x) for x in a.only.split(",")] if a.only else list(range(len(vaps)))
    with ThreadPoolExecutor(a.jobs) as ex:
        res = dict(zip(sel, ex.map(lambda p: one(p, infos[p], flash, a.fwsc, a.strict, units), sel)))
    rows = []
    for p, r in res.items():
        r.update(patch=p + 1, name=infos[p]["name"], tags=infos[p]["tags"])
        rows.append(r)
    (out / "results.json").write_text(json.dumps(rows, indent=1))
    rows.sort(key=lambda r: -max(r.get("c0_last", 0), r.get("c1_last", 0)))
    print(f"{'#':>3} {'patch':16} {'what':28} {'V':>2} {'S':>2}  core0 held/worst  core1 held/worst  over  Mac x")
    for r in rows:
        if "err" in r:
            print(f"{r['patch']:3} {r['name'][:16]:16} error {r['err'][-120:]}")
            continue
        print(f"{r['patch']:3} {r['name'][:16]:16} {r['tags'][:28]:28} {r['voices']:2} {r.get('sounding') or 0:2}  {r['c0_last']:5.1f} / {r['c0_worst']:5.1f}"
              f"    {r['c1_last']:5.1f} / {r['c1_worst']:5.1f}   {r['overruns']:4}  {r['mac']:4.2f}{'  STOPPED' if r['stopped'] else ''}")


def patch_cost(info):
    """the module's cost of one voice of this patch, in units of a saw + VCF partial (varia_module.c patch_cost)"""
    return info.get("cost", 1.0)


if __name__ == "__main__":
    main()
