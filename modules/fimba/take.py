#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""modules/fimba/fimba/ from FiMba-1's own tree (github.com/jadamsowers/fm1-fimba, a fork of FoMni's): its app (app/:
the project, the UI, its platform interface plat.h), its engine (dsp/: the tines, bodies, effects and patterns) and
its drawing (gfx.c) unchanged. Its fonts are FoMni's (the same gen_font.py and font set): felucca_font.h here only
includes modules/fomni/fomni/felucca_font.h. Changes for a module's RAM (272 KiB, one region; FiMba-1's engine alone
takes 266 KiB of it): the .pool section (the firmware's second RAM region) is gone, the host clears the module's RAM;
and the canvas is a strip of FIMBA_CV_ROWS rows (fimba_platform.inc draws each band strip by strip), not FiMba-1's
240 x 144. One more for the dock's keys: a key's sensed velocity scales its pluck (key_pluck). And for its keys'
notes (fm1-dock 1.1): the Keyboard layout's keys ask the host for them (key_ask). The platform under it
is fm1-dock's: fimba_platform.inc. Run it again on a new FiMba-1 (and set its VERSION as OM_VERSION there):
    modules/fimba/take.py ~/src/fm1-fimba        (FiMba-1 0485ed0, 0.6.1)"""
import shutil
import sys
from pathlib import Path

src = Path(sys.argv[1])
fw = src / "firmware/src"
out = Path(__file__).resolve().parent / "fimba"
for d in ["app", "dsp"]:
    (out / d).mkdir(parents=True, exist_ok=True)
for f in ["app/app.h", "app/plat.h", "app/project.c", "app/ui.c", "dsp/kalimba.c", "dsp/kalimba.h", "dsp/fastmath.h",
          "gfx.c"]:
    shutil.copy(fw / f, out / f)
for f, to in [("LICENSE", "LICENSE"), ("LICENSING.md", "LICENSING.md"),
              ("assets/fonts/Barlow-OFL.txt", "Barlow-OFL.txt"), ("assets/fonts/Terminus-LICENSE.txt", "Terminus-LICENSE.txt")]:
    shutil.copy(src / f, out / to)
(out / "felucca_font.h").write_text('/* fm1-dock: FoMni\'s fonts are FiMba-1\'s (modules/fimba/take.py) */\n'
                                     '#include "../../fomni/fomni/felucca_font.h"\n')


def sub(name, old, new):
    t = (out / name).read_text()
    assert t.count(old) == 1, (name, old, t.count(old))
    (out / name).write_text(t.replace(old, new))


POOL = '__attribute__((section(".pool")))'
sub("app/plat.h", "#define OM_POOL " + POOL, "#define OM_POOL                        /* fm1-dock: one RAM region (take.py) */")
sub("dsp/kalimba.c", "#define KM_POOL " + POOL, "#define KM_POOL                        /* fm1-dock: one RAM region (take.py) */")
sub("gfx.c", "#define CV_MAX (240u * 144u)      /* X0X: the main area, both bands, is 240 x 144 */\n"
    "static uint16_t cv_px[CV_MAX] " + POOL + ";",
    "#define CV_MAX (240u * FIMBA_CV_ROWS)   /* fm1-dock: a strip of the band (fimba_platform.inc, take.py) */\n"
    "static uint16_t cv_px[CV_MAX];")
for f in out.rglob("*.[ch]"):
    assert POOL not in f.read_text(), f
# the keys' force: a sensed key plucks as hard as it lands (FiMba-1's fixed 100 at a velocity of 100)
sub("app/ui.c", "    uint8_t i = ui.key_n[k];\n    km_pluck(cents, vel, pan, delay);",
    "    uint8_t i = ui.key_n[k];\n    vel = fimba_key_vel(k, vel);              /* fm1-dock: the key's velocity (take.py) */\n"
    "    km_pluck(cents, vel, pan, delay);")
# fm1-dock 1.1, keys and notes: the Keyboard layout's keys ask the host for their notes (hb_key_note: TRANSPOSE, PLAY;
# HB_NO_NOTE: the key plays nothing), the semitone note before FiMba-1's cents (km_keyboard_cents); the Tine layout's
# keys are scale degrees: not asked
sub("app/ui.c", 'static int key_cents(int k) { return tune(km_keyboard_cents(proj.par[P_TRANSPOSE], octave_now(), k)); }\n',
    "static int key_cents(int k) { return tune(km_keyboard_cents(proj.par[P_TRANSPOSE], octave_now(), k)); }\n/* fm1-dock: the Keyboard layout's key k going down: key_cents, its note asked of the host first (hb_key_note:\n * TRANSPOSE, PLAY); 0: none, the key plays nothing (take.py) */\nstatic int key_ask(int k, int *c)\n{\n    uint32_t n = hb_key_note(H, (uint32_t)(53 + k + proj.par[P_TRANSPOSE] + 12 * octave_now()), (uint32_t)k,\n                             (uint32_t)fimba_key_vel(k, 100));\n    if (n == HB_NO_NOTE)\n        return 0;\n    *c = tune(100 * (int)n);\n    return 1;\n}\n")
sub("app/ui.c", "static void white_down(int w)\n{\n    if (ui.pat_on && keyboard()) {                   /* Keyboard: the keys held are the pattern's chord */\n        pool_hold(white_cents(w), ui.pool_fresh);\n        ui.pool_fresh = 0;\n        return;\n    }\n    key_pluck(WHITE_K[w], white_cents(w), 100, white_pan(w), 0);\n",
    "static void white_down(int w)\n{\n    int c = 0;\n    if (keyboard() && !key_ask(WHITE_K[w], &c))     /* fm1-dock: its note asked (take.py) */\n        return;\n    if (ui.pat_on && keyboard()) {                   /* Keyboard: the keys held are the pattern's chord */\n        pool_hold(c, ui.pool_fresh);\n        ui.pool_fresh = 0;\n        return;\n    }\n    key_pluck(WHITE_K[w], keyboard() ? c : white_cents(w), 100, white_pan(w), 0);\n")
sub("app/ui.c", '    if (keyboard()) {                                /* its own note (or, with the pattern, toward its chord) */\n        if (ui.pat_on)\n            pool_hold(key_cents(k), ui.pool_fresh), ui.pool_fresh = 0;\n        else\n            key_pluck(k, key_cents(k), 100, key_pan(k), 0);\n',
    '    if (keyboard()) {                                /* its own note (or, with the pattern, toward its chord) */\n        int c;\n        if (!key_ask(k, &c))                         /* fm1-dock: its note asked (take.py) */\n            return;\n        if (ui.pat_on)\n            pool_hold(c, ui.pool_fresh), ui.pool_fresh = 0;\n        else\n            key_pluck(k, c, 100, key_pan(k), 0);\n')
print("fimba/: taken from", src)
