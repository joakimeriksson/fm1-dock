#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""modules/flat20/flat20/ from FLAT-20's own tree (github.com/thenewwazoo/FLAT-20): its app (flat20.c), its MS-20
engine (ms20.h), the panel link's protocol (ms20_link.h), its canvas (gfx.c) and its drawn art and font (gen/)
unchanged, but for:
  - one split: app_main's start becomes app_init(), the body of its forever loop app_loop() (a do { } while (0), so a
    `continue` is still "the next pass"), its loop-wide variables file-level statics;
  - the canvas in .bss (a module's RAM is one region, cleared by the host);
  - fm1-dock's PLAY (hb_module.h "Keys and notes"): a key asks the host for its note (hb_key_note, in app_tick);
  - the encoders' stamps: the time they are read (the host has no scan time for them);
  - MIDI while a picture is worked out (gfx.c: hb_fm1.h's hbf_breathe);
  - the preset bank: a stamp of its own (BANK_STAMP: raise it when a new FLAT-20 changes what a saved patch means), and
    a bank fm1-dock's FLAT-20 0.3.2 saved is taken over: the presets the player changed, their jacks renumbered.
Its `#include "platform.c"` finds flat20/platform.c: fm1-dock's (flat20_platform.inc copied in, see there). Run it
again on a new FLAT-20:
    modules/flat20/take.py ~/src/FLAT-20        (FLAT-20 5446056, 0.8.0)"""
import re
import shutil
import sys
from pathlib import Path

src = Path(sys.argv[1]) / "firmware"
out = Path(__file__).resolve().parent / "flat20"
out.mkdir(exist_ok=True)
for f in ["src/ms20.h", "src/ms20_link.h", "src/gfx.c", "gen/felucca_font.h", "gen/panel_art.h"]:
    shutil.copy(src / f, out / Path(f).name)
shutil.copy(src.parent / "LICENSE", out / "LICENSE")

POOL = ' __attribute__((section(".pool")))'
g = (out / "gfx.c").read_text()
old = "static uint16_t cv_px[CV_MAX]" + POOL + ";"
assert g.count(old) == 1
g = g.replace(old, "static uint16_t cv_px[CV_MAX];                 /* fm1-dock: one RAM region (take.py) */")
for old, new in [("static inline void cv_pset(int32_t x, int32_t y, uint16_t c)\n{\n",
                  "/* fm1-dock: MIDI that comes while a picture is worked out is taken every 512 pixels, 8 rectangles (take.py) */\n"
                  "static uint32_t cv_nb;\n"
                  "#define CV_BREATHE(n) do { if ((cv_nb += (n)) >= 512u) { cv_nb = 0; hbf_breathe(); } } while (0)\n"
                  "static inline void cv_pset(int32_t x, int32_t y, uint16_t c)\n{\n    CV_BREATHE(1u);\n"),
                 ('    for (; *s; s++) {\n        uint32_t gi = glyph(',
                  '    for (; *s; s++) {\n        CV_BREATHE(128u);\n        uint32_t gi = glyph('),
                 ("    uint16_t sc = swap16(c);\n    y += cv_oy;", "    uint16_t sc = swap16(c);\n    CV_BREATHE(64u);\n    y += cv_oy;")]:
    assert g.count(old) == 1, old
    g = g.replace(old, new)
(out / "gfx.c").write_text(g)

s = (src / "src/flat20.c").read_text()


def sub(old, new):
    global s
    assert s.count(old) == 1, (old[:70], s.count(old))
    s = s.replace(old, new)


i = s.index("static void app_main(void)\n{\n")
j = s.index("    if (settings_load(&set, sizeof set)", i)
var = s[i:j].split("{\n", 1)[1]
assert var.count("fm1_") == 0
var = re.sub(r"/\*.*?\*/", "", var, flags=re.S)  # each declaration a static one, its comments left out
out_v = ["static " + " ".join(d.split()) + ";" for d in var.split(";") if d.strip()]
s = s[:i] + "/* fm1-dock: app_main's loop-wide variables, for app_init and app_loop (modules/flat20/take.py) */\n" + \
    "\n".join(out_v) + "\nstatic void app_init(void)                      /* fm1-dock: app_main up to its loop */\n{\n" + s[j:]
sub('''    wheel0 = wheel_view;

    for (;;) {
''', '''    wheel0 = wheel_view;
}

static void app_loop(void)                      /* fm1-dock: a pass of app_main's loop, from the host's draw() */
{
    do {
''')
# a key's note asked of the host (TRANSPOSE, PLAY; HB_NO_NOTE: the key plays nothing, and its key up neither)
sub('''            uint32_t nt = key_base + k;
            if (nt < 128u && !midi_in_put(''', '''            uint32_t nt = mi_w - mi_r >= MIQ ? 255u : hb_key_note(H, key_base + k, k, 100u);   /* fm1-dock (take.py) */
            if (mi_w - mi_r >= MIQ)
                continue;
            if (nt < 128u && !midi_in_put(''')
sub("""    y += cv_oy;
    if ((uint32_t)x >= cv_w || (uint32_t)y >= cv_h || !a)
        return;
""", """    y += cv_oy;
    CV_BREATHE(2u);                             /* fm1-dock (take.py) */
    if ((uint32_t)x >= cv_w || (uint32_t)y >= cv_h || !a)
        return;
""")
# the encoders: read when the host hands them over
i = s.index('''#ifndef DINGHY_HOST
    {
        static int16_t es[7];''')
j = s.index("#endif\n", i) + len("#endif\n")
s = s[:i] + s[j:]
sub('''    uint32_t f = irq_save();
    v = fm1_enc_take(e);
    *t = enc_t[e];
    irq_restore(f);
''', '''    v = fm1_enc_take(e);
    *t = fm1_ticks();                           /* fm1-dock: no scan time (take.py) */
''')
# the bank
sub('''static int bank_load(void)
{
    if (blob_load(0, &store, sizeof store) || store.stamp != (uint32_t)FLAT20_STAMP)
        return -1;
''', '''/* fm1-dock: a bank its FLAT-20 0.3.2 saved (format 3: 26 patches of 64 bytes, without f): the presets the player had
 * changed go in over the factory's (a preset left as 0.3.2's factory had it, by its hash, is the factory's of now);
 * the inputs' jacks are one up since (MIDI CLK is a new output before them). -1: no such bank (take.py) */
static int bank_032(void)
{
    static const uint32_t OLD[26] = {
        0x1FE58E3Cu, 0x099BBFF4u, 0x05C7322Du, 0x34E72B62u, 0xB76F5F03u, 0x3D4653CDu, 0x8B0A0449u, 0xA2429390u, 0xFFCB6279u,
        0xFF191F18u, 0x5DF7E104u, 0x0D2BE0B1u, 0xF7875C87u, 0xE3A1E4ABu, 0xBF47C7A6u, 0x640B927Fu, 0x2CC0BA06u, 0xBD1DE751u,
        0xBAE48D1Du, 0xD10A3D0Du, 0xD16EC92Du, 0xC883E91Du, 0x356387DEu, 0x301CBE29u, 0x1C5F8422u, 0x502ADB99u};
    static struct { uint32_t format; uint8_t b[26][64]; } o;
    uint32_t i, k, c;
    _Static_assert(NPRESET >= 26u && MS_NPARAM == 36u && MS_NCABLE == 8u && MS_NSRC == 24u, "0.3.2's patch");
    if (blob_load(0, &o, sizeof o) || o.format != 3u)
        return -1;
    memcpy(bank, FACTORY, sizeof bank);
    for (i = 0; i < 26u; i++) {
        uint32_t x = 2166136261u;
        for (k = 0; k < 64u; k++)
            x = (x ^ o.b[i][k]) * 16777619u;
        if (x == OLD[i])
            continue;
        memset(&bank[i], 0, sizeof bank[i]);
        memcpy(&bank[i], o.b[i], 64u);
        for (c = 0; c < 2u * MS_NCABLE; c++)
            if (bank[i].cable[c / 2u][c & 1u] > 22u)
                bank[i].cable[c / 2u][c & 1u]++;
    }
    return 0;
}
static int bank_load(void)
{
    if (blob_load(0, &store, sizeof store) || store.stamp != (uint32_t)FLAT20_STAMP)
        return bank_032();
''')
assert s.rstrip().endswith("    }\n}"), s[-40:]
s = s.rstrip()[:-len("    }\n}")] + "    } while (0);\n}\n"
(out / "flat20.c").write_text("/* fm1-dock: FLAT-20's firmware/src/flat20.c, split by modules/flat20/take.py: do not edit */\n" + s)
shutil.copy(Path(__file__).resolve().parent / "flat20_platform.inc", out / "platform.c")
print("flat20/: taken from", src.parent)
