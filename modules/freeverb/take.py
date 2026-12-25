#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""modules/freeverb/ from Jeremy-MW's own repository (github.com/Jeremy-MW/freeverb-fm1-dock): freeverb.c, its host
DSP tests (test/host.c, test/test_freeverb.py) and its LICENSE as they are there, and one change for the host as it is
since #139 (1.0): an effect's output is not clamped to 16 bits (a module's sum can be over 32767 before MASTER turns
it down, and the host clamps after MASTER), and the dry part is multiplied in 64 bits, so an input past 65535 does
not wrap. MIX 0 is then the input bit for bit at any level. Run it again on a new FREEVERB:
    modules/freeverb/take.py ~/src/freeverb-fm1-dock          (c9d272f)
The tests, from the repository's root: FM1_DOCK=. python3 modules/freeverb/test/test_freeverb.py"""
import shutil
import sys
from pathlib import Path

src = Path(sys.argv[1])
here = Path(__file__).resolve().parent
(here / "test").mkdir(exist_ok=True)
for f in ["freeverb.c", "LICENSE", "test/host.c", "test/test_freeverb.py"]:
    shutil.copy(src / f, here / f)


def sub(name, old, new):
    t = (here / name).read_text()
    assert t.count(old) == 1, (name, old, t.count(old))
    (here / name).write_text(t.replace(old, new))


sub("freeverb.c",
    "        lr[2 * i] = sat(((l * c.dry) >> 15) + ((wl * c.wet1 + wr * c.wet2 + 2048) >> 12));\n"
    "        lr[2 * i + 1] = sat(((r * c.dry) >> 15) + ((wr * c.wet1 + wl * c.wet2 + 2048) >> 12));\n",
    "        /* fm1-dock (take.py): not clamped, the host clamps after MASTER (a module's sum can be over 32767 before\n"
    "         * it); the dry part in 64 bits, so an input past 65535 does not wrap */\n"
    "        lr[2 * i] = (int32_t)(((int64_t)l * c.dry) >> 15) + ((wl * c.wet1 + wr * c.wet2 + 2048) >> 12);\n"
    "        lr[2 * i + 1] = (int32_t)(((int64_t)r * c.dry) >> 15) + ((wr * c.wet1 + wl * c.wet2 + 2048) >> 12);\n")
print("freeverb/: taken from", src)
