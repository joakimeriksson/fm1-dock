#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""modules/bassline/bassline/ from BASSLINE's own tree (github.com/Mighty-stack444/Bassline-fm1): its app (app/: the
project, the UI, its platform interface plat.h), its engine (dsp/: the bass, the loop, the progression, the arpeggiator)
and its drawing (gfx.c) unchanged. BASSLINE grew from FoMni, so this is modules/fomni/take.py's take: one change for a
module's RAM, the .pool section (the firmware's second RAM region) is gone, a module's RAM is one region the host
clears. Its fonts are FoMni's set (gen_font.py's "barlow"), the header modules/fomni/fomni/felucca_font.h unless
another is given (BASSLINE's tools/gen_font.py needs the Barlow TTFs, which its tree does not carry). The platform
under it is fm1-dock's: bassline_platform.inc. Run it again on a new BASSLINE:
    modules/bassline/take.py ~/src/Bassline-fm1 [FONT_H]        (BASSLINE 0.2, 622d011)"""
import shutil
import sys
from pathlib import Path

src = Path(sys.argv[1])
fw = src / "firmware/src"
here = Path(__file__).resolve().parent
out = here / "bassline"
for d in ["app", "dsp"]:
    (out / d).mkdir(parents=True, exist_ok=True)
for f in ["app/app.h", "app/plat.h", "app/project.c", "app/ui.c", "dsp/omni.c", "dsp/omni.h", "dsp/fastmath.h",
          "gfx.c"]:
    shutil.copy(fw / f, out / f)
for f, to in [("LICENSE", "LICENSE"), ("LICENSING.md", "LICENSING.md"),
              ("assets/fonts/Barlow-OFL.txt", "Barlow-OFL.txt"), ("assets/fonts/Terminus-LICENSE.txt", "Terminus-LICENSE.txt")]:
    shutil.copy(src / f, out / to)
shutil.copy(sys.argv[2] if len(sys.argv) > 2 else here.parent / "fomni/fomni/felucca_font.h", out / "felucca_font.h")


def sub(name, old, new):
    t = (out / name).read_text()
    assert t.count(old) == 1, (name, old, t.count(old))
    (out / name).write_text(t.replace(old, new))


POOL = '__attribute__((section(".pool")))'
sub("app/plat.h", "#define OM_POOL " + POOL, "#define OM_POOL                        /* fm1-dock: one RAM region (take.py) */")
sub("dsp/omni.c", "#define OM_POOL " + POOL, "#define OM_POOL                        /* fm1-dock: one RAM region (take.py) */")
sub("gfx.c", "static uint16_t cv_px[CV_MAX] " + POOL + ";", "static uint16_t cv_px[CV_MAX];   /* fm1-dock: one RAM region (take.py) */")
for f in out.rglob("*.[ch]"):
    assert POOL not in f.read_text(), f
print("bassline/: taken from", src)
