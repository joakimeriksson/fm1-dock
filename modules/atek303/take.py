#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""modules/atek303/atek303/ from ATEK303's own tree (github.com/animatek/FM1-Animatek, its atek303/ on fm1-base): its
app (app.c, app.h, the factory presets and the splash), its voice, pattern generator and effects (dsp/) unchanged,
and from fm1-base the platform interface (plat.h), its maths (fastmath.h), its drawing (gfx.c) and its fonts
(felucca_font.h, made by fm1-base's tools/gen_font.py: Pillow). The platform under it is fm1-dock's:
atek303_platform.inc. Run it again on a new ATEK303:
    modules/atek303/take.py ~/src/FM1-Animatek [FONT_H]        (FM1-Animatek 3eaf19b: ATEK303 1.6.1, fm1-base e07ebca)
Its fm1-base is a submodule (atek303/base: git submodule update --init). FONT_H: gen_font.py's output made elsewhere when this Python's Pillow has no libraqm (see modules/amb/take.py).

ATEK303 on fm1-base has 370 KiB of RAM (40 KiB and a 330 KiB pool), a module 272 KiB. What changes, all settable in
ATEK303's own sources and off in its own build (its package stays byte for byte the same), set in module.cfg:
  - no .pool section (a module's RAM is one region, cleared by the host);
  - the plate reverb's lines in 16 bits (FX_RV_Q: a float's 4 bytes to 2, as its delay already keeps them);
  - the screen's canvas 240 x 128 instead of 240 x 144 (APP_CANVAS_PX: the tallest band ATEK303 draws, the dials and
    the pages under the ride since 1.5, but its splash, which a module does not show).
And for fm1-dock's PLAY (hb_module.h "Keys and notes"), in app.c's input(): a key of the play layer asks the host for
its note (TRANSPOSE, PLAY's scale lock; none: it plays nothing), and a key's key up ends the note its key down played
(it was worked out again at the octave of the moment)."""
import re
import shutil
import subprocess
import sys
from pathlib import Path

src = Path(sys.argv[1])
app = src / "atek303/app"
base = src / "atek303/base"                   # (a link to fm1-base, checked out beside it: its clonar-terceros.sh)
out = Path(__file__).resolve().parent / "atek303"
(out / "dsp").mkdir(parents=True, exist_ok=True)
for f in ["app.c", "app.h", "factory_presets.h", "splash_img.h", "dsp/atek_voice.c", "dsp/atek_voice.h",
          "dsp/acid_pattern.c", "dsp/acid_pattern.h", "dsp/fx.c", "dsp/fx.h", "dsp/LICENSE-open303.txt"]:
    shutil.copy(app / f, out / f)
for f in ["include/plat.h", "include/fastmath.h", "device/gfx.c"]:
    shutil.copy(base / f, out / Path(f).name)
for f, to in [(src / "LICENSE", "LICENSE"), (base / "assets/fonts/Barlow-OFL.txt", "Barlow-OFL.txt"),
              (base / "assets/fonts/Terminus-LICENSE.txt", "Terminus-LICENSE.txt")]:
    shutil.copy(f, out / to)
if len(sys.argv) > 2:
    shutil.copy(sys.argv[2], out / "felucca_font.h")
else:
    subprocess.run([sys.executable, str(base / "tools/gen_font.py"), str(out / "felucca_font.h")], check=True)


def sub(name, old, new, count=1):
    t = (out / name).read_text()
    assert t.count(old) == count, (name, old, t.count(old))
    (out / name).write_text(t.replace(old, new))


POOL = '__attribute__((section(".pool")))'
# OPTIONS saved by fm1-dock's ATEK303 1.2 are OPT1 records (no CLK OFFSET): moved over as OPT2 with the offset at 0 ms,
# as 1.2 played (upstream reads only OPT2 and OPT3, older ones going back to the defaults)
sub("app.c", "    if (n > 0 && opt.magic == OPT2_MAGIC) {",
    "    if (n > 0 && opt.magic == 0x4F505431u) {   /* fm1-dock: an OPT1 record (its 1.2): CLK OFFSET in, at 0 ms (take.py) */\n"
    "        for (i = OP_N - 3; i > OP_CLK_OFS; i--)\n"
    "            opt.v[i] = opt.v[i - 1];\n"
    "        opt.v[OP_CLK_OFS] = CLK_OFS_MAX;\n"
    "        opt.magic = OPT2_MAGIC;\n"
    "    }\n"
    "    if (n > 0 && opt.magic == OPT2_MAGIC) {")
sub("plat.h", "#define PLAT_POOL " + POOL, "#define PLAT_POOL                      /* fm1-dock: one RAM region (take.py) */")
sub("dsp/fx.c", "#define FX_POOL " + POOL, "#define FX_POOL                        /* fm1-dock: one RAM region (take.py) */")
sub("gfx.c", "static uint16_t cv_px[CV_MAX] " + POOL + ";", "static uint16_t cv_px[CV_MAX];   /* fm1-dock: one RAM region (take.py) */")
# the keys (app.c input()): the play layer's note asked of the host (hb_key_note: TRANSPOSE, PLAY; HB_NO_NOTE: the key
# plays nothing), and each key's note kept from its key down for its key up (not worked out again at the octave now)
sub("app.c", 'static void input(void)\n{\n    uint32_t keys, btn = plat_buttons(), k;',
    'static uint8_t key_held[NKEYS];               /* fm1-dock: the note each key played at key down (0xFF none; take.py) */\nstatic void input(void)\n{\n    uint32_t keys, btn = plat_buttons(), k;')
sub("app.c", '            continue;                          /* (its release: a note off for nothing, harmless) */\n        }',
    '            key_held[k] = (uint8_t)note;       /* fm1-dock (take.py) */\n            continue;                          /* (its release: a note off for nothing, harmless) */\n        }')
sub("app.c", '            } else\n                post(EV_NOTE_ON, (uint32_t)note, v);\n            midi_note_out(note, v ? v : 1u);\n        } else if (!(keys & bit) && (ui.keys & bit)) {\n',
    '            } else {                           /* fm1-dock: the note asked of the host (TRANSPOSE, PLAY; take.py) */\n                note = (int32_t)hb_key_note(H, (uint32_t)note, k, v ? v : 1u);\n                if (note == (int32_t)HB_NO_NOTE) {\n                    key_held[k] = 0xFFu;\n                    continue;\n                }\n                post(EV_NOTE_ON, (uint32_t)note, v);\n            }\n            key_held[k] = (uint8_t)note;\n            midi_note_out(note, v ? v : 1u);\n        } else if (!(keys & bit) && (ui.keys & bit)) {\n            if (key_held[k] == 0xFFu)          /* fm1-dock: no note at key down: none to end; else the one played */\n                continue;\n            note = key_held[k];\n')
# the ride and the dials take up to 23 ms to work out: MIDI that comes meanwhile is taken at every 32nd column of the
# ride's layers and every fourth row of a dial (hb_fm1.h's hbf_breathe; the app's MIDI is a queue its render reads)
t = (out / "app.c").read_text()
i = t.index("static void draw_ride_at(int32_t at_y, float bike_x, int with_oct)\n{")
j = t.index("\n}\n", i)
b = t[i:j]
col = "    for (x = 0; x < 240; x++) {"
assert b.count(col) >= 2, b.count(col)
b = re.sub(r"(    for \(x = 0; x < 240; x\+\+\) \{[^\n]*\n)", r"\1        if (!(x & 31)) hbf_breathe();          /* fm1-dock (take.py) */\n", b)
t = t[:i] + b + t[j:]
row = "    for (y = y0; y < y1; y++) {\n        float dy = (float)y + 0.5f - cy, dy2 = dy * dy, ho2 = (R + 1.0f) * (R + 1.0f) - dy2, ho, hi, hc;\n        int32_t xo0, xo1, xi0, xi1;\n"
assert t.count(row) == 1, t.count(row)
t = t.replace(row, row + "        if (!(y & 3)) hbf_breathe();           /* fm1-dock (take.py) */\n")
(out / "app.c").write_text(t)
for f in list(out.glob("*.[ch]")) + list(out.glob("dsp/*.[ch]")):
    assert POOL not in f.read_text(), f
rev = subprocess.run(["git", "-C", str(src), "describe", "--tags", "--always"], capture_output=True, text=True).stdout.strip()
print("atek303/: taken from", src, rev)
