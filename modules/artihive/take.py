#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""modules/artihive/artihive/ from ARTIHIVE's own tree (KHAV's, on Dinghy): its app and DSP unchanged, but
for one split: app_main's start becomes app_init(), the body of its forever loop app_loop() (a do { } while (0),
so a `continue` is still "the next pass"), its loop-wide variables file-level statics, and its boot screen's
3.6 s hold and 0.35 s wait gone (a module's init must return); and for a module's
272 KiB of RAM: the .pool sections in .bss (a module's RAM is one region, cleared by the host), the delay lines'
length DFRAMES and the TIME law's top DELAY_MAX_FRAMES settable (module.cfg: ~1 s instead of 2.04 s), and the
six textured themes' patina maps (gen/*_texture*.h, 86 KB of flash) left out: those themes are their plain
colour field. And for fm1-dock's keys and notes (1.1): its poly mode's keys ask the host for their notes. Its
`#include "platform.c"` finds artihive/platform.c: fm1-dock's (artihive_platform.inc copied in, see there).
Run it again on a new ARTIHIVE:
    modules/artihive/take.py ~/src/artihive        (ARTIHIVE 2.0.3, ed53f4b)"""
import shutil
import sys
from pathlib import Path

src = Path(sys.argv[1]) / "firmware"
out = Path(__file__).resolve().parent / "artihive"
out.mkdir(exist_ok=True)
for f in ["gen/artihive_tables.h", "gen/felucca_font.h"]:
    shutil.copy(src / f, out / Path(f).name)
for f in ["LICENSE", "LICENSING.md"]:
    shutil.copy(src.parent / f, out / f)


def sub(t, old, new, n=1):
    assert t.count(old) == n, (old[:70], t.count(old))
    return t.replace(old, new)


# the delay's geometry, settable
t = (src / "src/artihive_dsp.h").read_text()
for name in ("DFRAMES", "DELAY_MAX_FRAMES"):
    line = next(x for x in t.splitlines() if x.startswith(f"#define {name} "))
    t = sub(t, line + "\n", f"#ifndef {name}                                  /* fm1-dock: settable (modules/artihive/take.py) */\n"
            + line + "\n#endif\n")
(out / "artihive_dsp.h").write_text(t)

# the canvas: no patina maps (the themes' plain fields), its RAM in .bss
g = (src / "src/gfx.c").read_text()
for h in ("oxide_texture.h", "blush_texture.h", "pastel_textures.h"):
    g = sub(g, f'#include "{h}"\n', "")
g = sub(g, ' __attribute__((section(".pool")))', "")
a = g.index("static void cv_oxide(uint32_t ox, uint32_t oy)\n{")
b = g.index("\n}\n", a) + 3
g = g[:a] + ("static void cv_oxide(uint32_t ox, uint32_t oy)   /* fm1-dock: the patina maps left out (take.py) */\n"
             "{\n    (void)ox;\n    (void)oy;\n}\n") + g[b:]
(out / "gfx.c").write_text(g)

s = (src / "src/artihive.c").read_text()
s = sub(s, '__attribute__((section(".pool"), aligned(4)))', "__attribute__((aligned(4)))")
s = sub(s, '''static void app_main(void)
{
    uint32_t prev_keys = 0, t_draw = 0, save_hold = 0, mutate_hold = 0, theme_hold = 0;
    uint8_t save_suppress = 0;
    uint32_t k;
''', '''/* fm1-dock: app_main's loop-wide variables, for app_init and app_loop (modules/artihive/take.py) */
static uint32_t prev_keys = 0, t_draw = 0, save_hold = 0, mutate_hold = 0, theme_hold = 0;
static uint8_t save_suppress = 0;
static uint32_t k;
static void app_init(void)                      /* fm1-dock: app_main up to its loop */
{
''')
s = sub(s, "        { uint32_t ready_ms = fm1_ms; while (fm1_ms - ready_ms < 350u) platform_poll(); }\n", "")
s = sub(s, "        while (fm1_ms - boot_ms < BOOT_HOLD_MS) {\n",
        "        while (0) {                             /* fm1-dock: no boot hold (a module's init returns) */\n")
s = sub(s, '''    draw_status();

    for (;;) {
''', '''    draw_status();
}

static void app_loop(void)                      /* fm1-dock: a pass of app_main's loop, from the host's draw() */
{
    do {
''')
assert s.rstrip().endswith("    }\n}"), s[-40:]
s = s.rstrip()[:-len("    }\n}")] + "    } while (0);\n}\n"
# fm1-dock 1.1: its poly mode's keys ask the host for their notes (hb_key_note: TRANSPOSE, PLAY; HB_NO_NOTE none), a
# voice keeps the note its key down sent (its MIDI note off, no longer worked out again at key up), and voices of the
# host's PLAY are key 27's (key_play in artihive_module.c)
for old, new in [
        ('static int8_t poly_key_voice[27], poly_voice_key[NV];\n',
         "static int8_t poly_key_voice[28], poly_voice_key[NV];   /* (fm1-dock: key 27, the host's PLAY: key_play) */\nstatic int16_t poly_voice_note[NV], poly_voice_dn[NV];   /* (fm1-dock: the note voice v's key down sent, and the host's\n                                                         * shift of it, hb_key_note: TRANSPOSE, PLAY) */\nstatic uint8_t poly_played;                             /* (fm1-dock: key_play played: the next pass redraws) */\n"),
        ('static void poly_set_pitch(uint32_t v,uint32_t key){int32_t note=12*((int32_t)poly_octave+1)+(int32_t)poly_root+(int32_t)key;int32_t spread=((int32_t)v*2-7)*(int32_t)poly_detune/8;a_inc[v]=inc_of(note*256+spread);}\n',
         'static int32_t poly_note(uint32_t v){return poly_voice_key[v]<27?12*((int32_t)poly_octave+1)+(int32_t)poly_root+(int32_t)poly_voice_key[v]+poly_voice_dn[v]:poly_voice_note[v];}   /* (fm1-dock) */\nstatic void poly_set_pitch(uint32_t v){int32_t note=poly_note(v);int32_t spread=((int32_t)v*2-7)*(int32_t)poly_detune/8;a_inc[v]=inc_of(note*256+spread);}\n'),
        ('static void poly_retune(void){uint32_t v;for(v=0;v<NV;v++)if(poly_voice_key[v]>=0)poly_set_pitch(v,(uint32_t)poly_voice_key[v]);}\n',
         'static void poly_retune(void){uint32_t v;for(v=0;v<NV;v++)if(poly_voice_key[v]>=0)poly_set_pitch(v);}\n'),
        ('            int32_t note=12*((int32_t)poly_octave+1)+(int32_t)poly_root+poly_voice_key[v];\n',
         '            int32_t note=poly_note(v);\n'),
        ('        if(a_poly){\n',
         '        if(a_poly){\n            if(poly_played){poly_played=0;redraw=1;}   /* (fm1-dock) */\n'),
        ('                if(down&(1u<<k)){uint32_t v=poly_alloc(k);poly_key_voice[k]=(int8_t)v;poly_voice_key[v]=(int8_t)k;poly_age[v]=++poly_clock;vvel[v]=127u;touch_mask|=1u<<v;poly_set_pitch(v,k);ui.voice=(uint8_t)v;ui.pair=(uint8_t)(v>>1);midi_send(0x90u|(ui.ch?ui.ch-1u:0u),(uint8_t)(12u*(poly_octave+1u)+poly_root+k),127u);redraw=1;}\n                if(up&(1u<<k)){int32_t v=poly_key_voice[k];if(v>=0){touch_mask&=~(1u<<(uint32_t)v);vvel[(uint32_t)v]=0;poly_voice_key[(uint32_t)v]=-1;poly_key_voice[k]=-1;midi_send(0x80u|(ui.ch?ui.ch-1u:0u),(uint8_t)(12u*(poly_octave+1u)+poly_root+k),0);}}\n',
         '                if(down&(1u<<k)){uint32_t n0=12u*(poly_octave+1u)+poly_root+k,n=hb_key_note(H,n0,k,127u);if(n!=HB_NO_NOTE){uint32_t v=poly_alloc(k);poly_key_voice[k]=(int8_t)v;poly_voice_key[v]=(int8_t)k;poly_voice_note[v]=(int16_t)n;poly_voice_dn[v]=(int16_t)((int32_t)n-(int32_t)n0);poly_age[v]=++poly_clock;vvel[v]=127u;touch_mask|=1u<<v;poly_set_pitch(v);ui.voice=(uint8_t)v;ui.pair=(uint8_t)(v>>1);midi_send(0x90u|(ui.ch?ui.ch-1u:0u),(uint8_t)n,127u);redraw=1;}}   /* (fm1-dock: its note asked of the host, HB_NO_NOTE none) */\n                if(up&(1u<<k)){int32_t v=poly_key_voice[k];if(v>=0){touch_mask&=~(1u<<(uint32_t)v);vvel[(uint32_t)v]=0;poly_voice_key[(uint32_t)v]=-1;poly_key_voice[k]=-1;midi_send(0x80u|(ui.ch?ui.ch-1u:0u),(uint8_t)poly_voice_note[(uint32_t)v],0);}}   /* (fm1-dock: the note its key down sent) */\n'),
        ]:
    s = sub(s, old, new)
(out / "artihive.c").write_text("/* fm1-dock: ARTIHIVE's firmware/src/artihive.c, split by modules/artihive/take.py: do not edit */\n" + s)
shutil.copy(Path(__file__).resolve().parent / "artihive_platform.inc", out / "platform.c")
print("artihive/: taken from", src.parent)
