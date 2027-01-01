#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Scintilla (joakimeriksson/scintilla-fm1) into this module: its engine (engine/) and its app
(firmware/firmware/src/scintilla.c, as app/scintilla.c), both as they are in a commit (HEAD by default; never the
working tree, which may hold work in progress).
  modules/scintilla/take.py ~/work/synthex-fm1 [REV]
Built with -DHB_MODULE (module.cfg) the app takes its platform from sc_harbor.h (fm1-dock's: the host's
calls, as CS-1's), leaves the DIN jack to the host (its MIDI comes through midi()) and runs as
app_init() once and app_loop() a pass; the module's ui() fills its key_vel / key_press from the host's
key events (sc_module.c). For fm1-dock's PLAY (hb_module.h "Keys and notes") a key asks the host for its note
(KEY_NOTE, sc_harbor.h's hb_key_note; 255: the key plays nothing, its key up and pressure neither). This checks
that the app still has those, and fails if it does not."""
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
src, rev = Path(sys.argv[1]), sys.argv[2] if len(sys.argv) > 2 else "HEAD"


def git(*a):
    return subprocess.run(["git", "-C", str(src), *a], capture_output=True, check=True).stdout


commit = git("rev-parse", "--verify", rev + "^{commit}").decode().strip()
app = git("show", f"{commit}:firmware/firmware/src/scintilla.c").decode()
for need in ('#ifdef HB_MODULE', '#include "sc_harbor.h"', "static void app_init(void)", "static void app_loop(void)",
             "static void app_audio(int32_t *out, uint32_t n)", "static void redraw_all(void)",
             "static uint8_t key_vel[27], key_press[27]", "static void note_on(", "static void note_off("):
    if need not in app:
        raise SystemExit(f"take.py: scintilla.c has no {need!r}: the module needs it (sc_module.c)")
# a key's note asked of the host (KEY_NOTE: sc_harbor.h's hb_key_note, TRANSPOSE, PLAY; 255: the key plays nothing)
for old, new in [('''#ifndef KEY_BASE
#define KEY_BASE(n) ((void)0)
#endif
''', '''#ifndef KEY_BASE
#define KEY_BASE(n) ((void)0)
#endif
#ifndef KEY_NOTE
#define KEY_NOTE(n, k, vel) (n)                 /* the note key k plays (fm1-dock: TRANSPOSE, PLAY; 255 none) */
#endif
'''), ('''            held[k] = (uint8_t)(base + k);
            key_press[k] = press_sent[k] = 0;
''', '''            held[k] = (uint8_t)KEY_NOTE(base + k, k, set.vel_on ? key_vel[k] : 100u);
            if (held[k] == 255u) continue;
            key_press[k] = press_sent[k] = 0;
'''), ('''        if (up >> k & 1u) { note_off(held[k]);''', '''        if (up >> k & 1u && held[k] != 255u) { note_off(held[k]);'''),
      ('''        if (set.at_on && keys >> k & 1u && key_press[k] != press_sent[k]) {''',
       '''        if (set.at_on && keys >> k & 1u && held[k] != 255u && key_press[k] != press_sent[k]) {''')]:
    if app.count(old) != 1:
        raise SystemExit(f"take.py: scintilla.c's keys have changed: {old.strip()[:60]!r}")
    app = app.replace(old, new)


# its loop's MIDI reader in a function: the module's midi() calls it for each message at once, within a drawing too
# (HB_F_DRAW_MIDI, hb_fm1.h's hbf_play). What it changes is marked before it is drawn, not after
def split_midi(s):
    a = "    while (midi_get(&st, &d1, &d2) || din_get(&st, &d1, &d2)) {   /* USB-MIDI, then the DIN jack */\n"
    z = "    if (sus_pending && !sustain) sus_release();\n    aftertouch(keys);\n"
    p = ("    if (patch_dirty) { sc_post(&syn, SC_EV_PATCH, 0, 0); patch_dirty = perf_dirty = 0; }\n"
         "    else if (perf_dirty) { sc_post(&syn, SC_EV_PERF, 0, 0); perf_dirty = 0; }\n")
    f = "static void app_loop(void)\n{\n"
    for x in (a, z, p, f, "    uint8_t st, d1, d2;\n    platform_poll();\n",
              "            draw_head(set.preset, (int)edited, cpu);\n            edited_drawn = edited;\n"):
        if s.count(x) != 1:
            raise SystemExit(f"take.py: scintilla.c's MIDI or drawing has changed: {x.strip()[:60]!r}")
    i, j = s.index(a), s.index(z)
    body = s[i:j]
    s = s[:i] + "    midi_in();\n" + s[j:]
    s = s.replace("    uint8_t st, d1, d2;\n    platform_poll();\n", "    platform_poll();\n")
    s = s.replace("            draw_head(set.preset, (int)edited, cpu);\n            edited_drawn = edited;\n",
                  "            edited_drawn = edited;           /* (fm1-dock: before it draws: a CC may come meanwhile) */\n"
                  "            draw_head(set.preset, (int)edited_drawn, cpu);\n")
    return s.replace(f, "/* fm1-dock: app_loop's MIDI in, in a function (modules/scintilla/take.py) */\nstatic void midi_in(void)\n{\n"
                     "    uint32_t k;\n    uint8_t st, d1, d2;\n" + body + p + "}\n\n" + f)


app = split_midi(app)
names = [n for n in git("ls-tree", "--name-only", f"{commit}:engine").decode().split() if re.fullmatch(r"sc_\w+\.[ch]", n)]
(HERE / "engine").mkdir(exist_ok=True)
for old in (HERE / "engine").glob("sc_*.[ch]"):   # (upstream's removed files go too)
    if old.name not in names:
        old.unlink()
for n in names:
    (HERE / "engine" / n).write_bytes(git("show", f"{commit}:engine/{n}"))
(HERE / "app").mkdir(exist_ok=True)
(HERE / "app" / "scintilla.c").write_text(app)
print(f"modules/scintilla: engine/ and app/scintilla.c taken from {src} at {commit[:7]}")
