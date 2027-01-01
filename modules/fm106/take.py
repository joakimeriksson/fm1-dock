#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""modules/fm106/fm106/ from FM-106's own tree (github.com/PatttF/fm-106): its app, engine, presets and
effects unchanged, but for what a module's RAM and host need: its .pool arrays in .bss (a module's RAM is
one region, cleared by the host), and no app_main (the host calls fm106_app_init and fm106_app_frame, the
split FM-106 has for its web build); and for fm1-dock's PLAY (hb_module.h "Keys and notes"), a key asks the
host for its note (hb_key_note). Its `#include "platform.c"` finds fm106/platform.c: fm1-dock's
(fm106_platform.inc copied in, see there); and its MIDI in is a function (split_midi). Run it again on a new FM-106:
    modules/fm106/take.py ~/src/fm-106        (FM-106 db59d58)"""
import re
import shutil
import sys
from pathlib import Path

src = Path(sys.argv[1]) / "firmware"
out = Path(__file__).resolve().parent / "fm106"
out.mkdir(exist_ok=True)
for f in ["src/fm106_adsr.h", "src/fm106_chorus.h", "src/fm106_engine.h", "src/fm106_fx.h", "src/fm106_fx_tables.h",
          "src/fm106_osc.h", "src/fm106_presets.h", "src/fm106_seq.h", "src/fm106_sysex.h", "src/fm106_tables.h",
          "src/fm106_vcf.h", "src/gfx.c", "gen/felucca_font.h"]:
    shutil.copy(src / f, out / Path(f).name)
for f in ["LICENSE", "LICENSING.md", "README.md"]:
    shutil.copy(src.parent / f, out / f)
POOL = ' __attribute__((section(".pool")))'
for f in ["fm106_fx.h", "gfx.c"]:
    t = (out / f).read_text()
    assert POOL in t, f
    (out / f).write_text(t.replace(POOL, ""))

s = (src / "src/fm106.c").read_text()
main = '''#ifndef FM106_WEB
static void app_main(void)
{
    fm106_app_init();
    for (;;) {
        fm106_app_frame();
    }
}
#endif
'''
assert s.count(main) == 1 and s.endswith(main), s[-200:]
# a key's note asked of the host (hb_key_note: TRANSPOSE, PLAY; 255: the key plays nothing, and its key up neither)
for old, new in [('''                held[k] = (uint8_t)(base + k);
''', '''                held[k] = (uint8_t)hb_key_note(H, base + k, k, 100u);   /* (fm1-dock: TRANSPOSE, PLAY; 255 none) */
                if (held[k] == 255u) continue;
'''), ('''            if (up >> k & 1u) {
                if (g_synth.midi_local) fm106_key_off(&g_synth, held[k]);
''', '''            if (up >> k & 1u && held[k] != 255u) {
                if (g_synth.midi_local) fm106_key_off(&g_synth, held[k]);
''')]:
    assert s.count(old) == 1, old
    s = s.replace(old, new)
# its MIDI in, a function of its own (fm106_module.c takes a message there at once too, while the screen is drawn), and
# what has to be drawn or kept, where that function sees it; the flag cleared before the drawing, not after
def split_midi(s):
    def one(old, new):
        nonlocal s
        assert s.count(old) == 1, old
        s = s.replace(old, new)
    a = "        while (midi_get(&st, &d1, &d2)) {\n"
    z = "\n        /* 5. Voice LEDs + keyboard lit tracking */\n"
    assert s.count(a) == 1 and s.count(z) == 1
    i, j = s.index(a), s.index(z)
    body = s[i + len(a):j]
    assert body.endswith("            }\n        }\n")
    s = s[:i] + "        while (midi_get(&st, &d1, &d2)) fm106_midi_in(st, d1, d2);\n" + s[j:]
    body = body[:-len("        }\n")].replace("continue;", "return;")
    body = "\n".join(x[8:] if x.startswith("        ") else x for x in body.split("\n"))
    m = re.search(r"^    static uint32_t t_change = 0, dirty_save = 0;\n", s, re.M)
    d = re.search(r"^    static (\w+) dirty_screen = 1;[^\n]*\n", s, re.M)
    assert m and d
    s = s.replace(m[0], "").replace(d[0], "")
    f = re.search(r"^(static )?void fm106_app_frame\(void\)", s, re.M)
    s = (s[:f.start()] + "/* fm1-dock: app_frame's MIDI in, one message, in a function (modules/fm106/take.py) */\n"
         "static uint32_t t_change, dirty_save;\nstatic " + d[1] + " dirty_screen = 1;\n"
         "static void fm106_midi_in(uint8_t st, uint8_t d1, uint8_t d2)\n{\n" + body + "}\n\n" + s[f.start():])
    one("            dirty_screen = 0;\n            t_last_top = fm1_ms;\n", "            t_last_top = fm1_ms;\n")
    one("        if (dirty_screen) {\n            if (g_ui_mode == UI_MODE_MENU) {\n",
        "        if (dirty_screen) {\n            dirty_screen = 0;   /* (fm1-dock: before it draws: a CC may come meanwhile) */\n"
        "            if (g_ui_mode == UI_MODE_MENU) {\n")
    return s


# the pedal up with the arpeggiator on: the notes let go under the pedal leave the arpeggio too (it played them for ever)
a = "            if (old_hold && !g_synth.hold_pedal) {\n"
assert s.count(a) == 1
s = s.replace(a, a + "                for (uint32_t i = 0; g_synth.arp_on && i < 4u; i++) g_synth.arp_pool[i] &= g_synth.keys_down[i];   /* fm1-dock (take.py) */\n")
s = split_midi(s)
s = s[:-len(main)] + "/* fm1-dock: no app_main; the host calls fm106_app_init and fm106_app_frame (modules/fm106/take.py) */\n"
(out / "fm106.c").write_text("/* fm1-dock: FM-106's firmware/src/fm106.c, taken by modules/fm106/take.py: do not edit */\n" + s)
shutil.copy(Path(__file__).resolve().parent / "fm106_platform.inc", out / "platform.c")
print("fm106/: taken from", src.parent)
