#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""va-fm1's engine into this module (engine/), built for VARIA: its public tables (made by formulas,
tools/gen_public_tables.mjs) and every waveform drawn at run time (the engine's VA_RUNTIME_OSC branch, resolved
here by unifdef); then the module's own patches (make_presets.py). The patch layout (tools/vapatch.py) and packer
(tools/vapz.py) came from va-fm1's too, but are VARIA's own since 0.2 (the MFX fields, the 'M' trailer): they are not
copied, and engine/va_patch.h and engine/vaz_default.h are made from them (check va-fm1's for new fields by hand).
engine/va_mfx.c is VARIA's own.
    modules/varia/take.py VA_FM1          (VA_FM1: a va-fm1 checkout; or the environment's VA_FM1)"""
import os
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
arg = sys.argv[1] if len(sys.argv) > 1 else os.environ.get("VA_FM1")
if not arg:
    sys.exit(__doc__)
src = Path(arg).expanduser()
# (a Rosetta-translated python cannot start Apple's git shim: run it natively, as synthex-fm1's fm1/run.py runs cc)
tr = subprocess.run(["sysctl", "-n", "sysctl.proc_translated"], capture_output=True, text=True).stdout.strip() == "1"
NATIVE = ["arch", "-arm64"] if tr else []
eng, tools = HERE / "engine", HERE / "tools"
eng.mkdir(exist_ok=True)
tools.mkdir(exist_ok=True)
# the public tables, made again from their formulas: what va-fm1 holds must be what the generator makes
subprocess.run(["node", str(src / "tools/gen_public_tables.mjs")], check=True, capture_output=True)
for f in ("va_engine.c", "va_engine.h"):                      # the run-time waveforms' branch only
    subprocess.run([*NATIVE, "unifdef", "-DVA_RUNTIME_OSC=1", "-o", str(eng / f), str(src / "engine" / f)])
    if "VA_RUNTIME_OSC" in (eng / f).read_text():
        sys.exit(f"unifdef {f}: the branch is still there")
for f in ("va_math.h", "va_tables_public.h"):
    shutil.copy(src / "engine" / f, eng / f)
subprocess.run([sys.executable, str(tools / "vapatch.py"), "header"], check=True)   # (VARIA's: with the MFX)
subprocess.run([sys.executable, str(tools / "vapz.py"), "header"], check=True)
for f in ("va_tables.h", "va_wtflash.h"):                    # (the engine's other branch: not VARIA's)
    (eng / f).unlink(missing_ok=True)
shutil.copy(src / "tools/gen_public_tables.mjs", tools / "gen_public_tables.mjs")
rev = subprocess.run([*NATIVE, "git", "-C", str(src), "rev-parse", "--short", "HEAD"],
                     capture_output=True, text=True).stdout.strip()
old = (eng / "VERSION").read_text().splitlines() if (eng / "VERSION").exists() else []
own = [ln for ln in old if ln.startswith("VARIA ")]          # (VARIA's own version line stays)
(eng / "VERSION").write_text("".join(ln + "\n" for ln in own) + f"va-fm1 {rev}, public tables, run-time waveforms\n")
subprocess.run([sys.executable, str(HERE / "make_presets.py")], check=True)
print(f"engine from va-fm1 {rev}")
