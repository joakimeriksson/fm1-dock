#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""modules/hyp/hyp/ from HYP-1's own tree (github.com/RustyPawz/fm1-HYP1, RedtailWorks' fork of AMB-1, with its base/
submodule, fm1-base): its app, UI, runner, pieces and engine unchanged but for RAM (GPL-3.0-only), and from fm1-base
the platform interface (plat.h, MPL-2.0), its maths (fastmath.h), its drawing (gfx.c) and its fonts (felucca_font.h,
made by fm1-base's tools/gen_font.py in HYP-1's face, Chakra Petch, as HYP-1's build.sh asks for it). The changes for a
module's RAM: the .pool section (fm1-base's second RAM region) is gone, a module's RAM is one region the host clears;
the plate's delay lines in 16 bits and the FX ring settable (below). The platform under it is fm1-dock's:
hyp_platform.inc. Run it again on a new HYP-1:
    modules/hyp/take.py ~/src/fm1-HYP1 [FONT_H]        (HYP-1 1.5.83 825bf72, fm1-base 3ae2a65)
gen_font.py needs Pillow with libraqm (Debian's python3-pil and libraqm0 have it; macOS's wheels may not): FONT_H is
its output made elsewhere, e.g. in HYP-1's tree
    docker run --rm -v "$PWD:/src:ro" -v /tmp:/out -w /src -e X0X_FONTSET=chakra -e X0X_FONT_DIRS=/src/assets/fonts \\
      debian:bookworm-slim sh -c 'apt-get update && apt-get install -y python3-pil libraqm0 && \\
      python3 base/tools/gen_font.py /out/f.h'"""
import os
import shutil
import subprocess
import sys
from pathlib import Path

src = Path(sys.argv[1])
base = src / "base"
out = Path(__file__).resolve().parent / "hyp"
out.mkdir(exist_ok=True)
for f in ["app/app.c", "app/app.h", "app/project.c", "app/ui.c", "app/runner.c", "app/dsp/amb.c", "app/dsp/amb.h",
          "app/dsp/pats.h"]:
    shutil.copy(src / f, out / Path(f).name)
for f in ["include/plat.h", "include/fastmath.h", "device/gfx.c"]:
    shutil.copy(base / f, out / Path(f).name)
for f, to in [("LICENSE", "LICENSE"), ("LICENSING.md", "LICENSING.md"),
              ("assets/fonts/ChakraPetch-OFL.txt", "ChakraPetch-OFL.txt")]:
    shutil.copy(src / f, out / to)
if len(sys.argv) > 2:
    shutil.copy(sys.argv[2], out / "felucca_font.h")
else:
    env = {**os.environ, "X0X_FONTSET": "chakra", "X0X_FONT_DIRS": str(src / "assets/fonts")}
    subprocess.run([sys.executable, str(base / "tools/gen_font.py"), str(out / "felucca_font.h")], check=True, env=env)


def sub(name, old, new):
    t = (out / name).read_text()
    assert t.count(old) == 1, (name, old, t.count(old))
    (out / name).write_text(t.replace(old, new))


POOL = '__attribute__((section(".pool")))'
sub("plat.h", "#define PLAT_POOL " + POOL, "#define PLAT_POOL                      /* fm1-dock: one RAM region (take.py) */")
sub("amb.c", "#define EN_POOL " + POOL, "#define EN_POOL                         /* fm1-dock: one RAM region (take.py) */")
sub("gfx.c", "static uint16_t cv_px[CV_MAX] " + POOL + ";", "static uint16_t cv_px[CV_MAX];   /* fm1-dock: one RAM region (take.py) */")
# the power-on seed's carry lives in RAM a reset leaves (.noinit): a module's RAM has no such section and is cleared;
# the seed still mixes the counter and MASTER
sub("app.c", 'static uint32_t seed_carry __attribute__((section(".noinit")));',
    "static uint32_t seed_carry;              /* fm1-dock: a module's RAM, cleared (take.py) */")
# for a module's 272 KiB of RAM (HYP-1 on fm1-base has more), both settable and off in HYP-1's own build: the FX
# ring's length RB_N (beat repeat, reverse and tape stop read it), and the plate's delay lines in 16 bits (PL_Q: a
# float's 4 bytes to 2, as the tape keeps its samples; as modules/amb/take.py makes them for AMB-1, whose code it is)
sub("amb.c", "#define RB_N 21000\n", "#ifndef RB_N                                     /* fm1-dock: settable (take.py) */\n"
    "#define RB_N 21000\n#endif\n")
sub("amb.c", """static float pl_buf[DL_TOTAL] EN_POOL;
typedef struct {
    float *b;
    int n, i;
} dl_t;""", """#ifdef PL_Q                                       /* fm1-dock: the delay lines in 16 bits, PL_Q a unit (take.py) */
typedef int16_t pl_t;
static inline float pl_ld(pl_t v) { return (float)v * (1.0f / (float)PL_Q); }
static inline pl_t pl_st(float x)
{
    x *= (float)PL_Q;
    return (pl_t)(x > 32767.0f ? 32767.0f : x < -32767.0f ? -32767.0f : x + (x < 0.0f ? -0.5f : 0.5f));
}
#else
typedef float pl_t;
#define pl_ld(v) (v)
#define pl_st(x) (x)
#endif
static pl_t pl_buf[DL_TOTAL] EN_POOL;
typedef struct {
    pl_t *b;
    int n, i;
} dl_t;""")
sub("amb.c", """    return d->b[j < 0 ? j + d->n : j];
}""", """    return pl_ld(d->b[j < 0 ? j + d->n : j]);
}""")
sub("amb.c", """    d->b[d->i] = x;
    if (++d->i >= d->n)""", """    d->b[d->i] = pl_st(x);
    if (++d->i >= d->n)""")
sub("amb.c", """    float *p = pl_buf;""", """    pl_t *p = pl_buf;""")
sub("amb.c", """        pl_buf[i] = 0.0f;""", """        pl_buf[i] = 0;""")
# a fix, for upstream too: a repeat too long for the ring plays the next shorter one, but rpt_engage kept that shorter
# rate as the one held (brate), so fx_control saw the FX key's rate differ on every chunk and engaged it again: the
# repeat restarted each sixteenth (each chunk when stopped or on an outside clock), a click or a buzz in place of the
# loop. HYP-1's own ring (0.95 s) has it for Rpt 1/2 below 127 BPM; RB_N 11000 for Rpt 1/2 at every tempo and Rpt 1/4
# below 120. brate is the rate asked for
sub("amb.c", """    float len = RPT_BEATS[r] * 4.0f * step_len;
    while (len""", """    const int asked = r;                        /* fm1-dock: the rate held, what fx_control compares (take.py) */
    float len = RPT_BEATS[r] * 4.0f * step_len;
    while (len""")
sub("amb.c", "    brate = r;\n", "    brate = asked;\n")
sub("gfx.c", 'static inline void cv_pset(int32_t x, int32_t y, uint16_t c)\n{\n',
    "/* fm1-dock: a picture takes up to 29 ms to work out: MIDI that comes meanwhile is taken every 512 pixels, at every line and\n * rectangle (take.py; hb_fm1.h's hbf_breathe) */\nstatic uint32_t cv_nb;\n#define CV_BREATHE(n) ((cv_nb += (n)) >= 512u ? (void)(cv_nb = 0, hbf_breathe()) : (void)0)\nstatic inline void cv_pset(int32_t x, int32_t y, uint16_t c)\n{\n    CV_BREATHE(1u);\n")
sub("gfx.c", '    for (; *s; s++) {\n        uint32_t gi = glyph(',
    '    for (; *s; s++) {\n        CV_BREATHE(128u);\n        uint32_t gi = glyph(')   # (a letter is unpacked: slow)
sub("gfx.c", '    int32_t x1 = x + w, y1 = y + h + cv_oy, i;\n    uint16_t sc = swap16(c);\n',
    '    int32_t x1 = x + w, y1 = y + h + cv_oy, i;\n    uint16_t sc = swap16(c);\n    CV_BREATHE(64u);\n')
sub("ui.c", '    for (y = -r - 1; y <= r + 1; y++)\n        for (x = -r - 1; x <= r + 1; x++) {\n',
    '    for (y = -r - 1; y <= r + 1; y++)\n        for (x = -r - 1, CV_BREATHE(128u); x <= r + 1; x++) {   /* fm1-dock (take.py) */\n')          # (a knob's ring: a row at a time)
for f in out.glob("*.[ch]"):
    assert POOL not in f.read_text(), f
    assert 'section(".noinit")' not in f.read_text(), f
print("hyp/: taken from", src)
