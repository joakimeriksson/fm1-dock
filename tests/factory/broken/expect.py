#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The module factory's own test: each module in tests/factory/broken must fail tools/check_module.py, and fail the
check that names its bug (a check that passes broken modules is no check). Exit 1 if one passes or fails otherwise.
  tests/factory/broken/expect.py"""
import json
import subprocess
import sys
from pathlib import Path

SRC = Path(__file__).resolve().parents[3]
EXPECT = {                      # the module: the check that must fail, and a word its message must have
    "nan": ("undefined behaviour", "nan"),
    "overflow": ("range", "beyond 4x full scale"),
    "stuck": ("silent after release", "stuck note"),
}
out = SRC / "build" / "check-broken"
subprocess.run([sys.executable, str(SRC / "tools" / "check_module.py"), "--no-emu", "--out", str(out),
                *[str(Path(__file__).parent / n) for n in EXPECT]], cwd=SRC)
bad = 0
for name, (check, word) in EXPECT.items():
    r = json.loads((out / name / "report.json").read_text())
    c = next((c for c in r["checks"] if c["check"] == check), None)
    ok = not r["ok"] and c is not None and not c["ok"] and word in c["why"]
    print(f"{'ok  ' if ok else 'FAIL'} {name}: " + (f"fails '{check}': {c['why']}" if c else f"no check '{check}'"))
    bad += not ok
sys.exit(1 if bad else 0)
