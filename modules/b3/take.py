#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""modules/<this folder>/b3/ from B3 ORGAN's own tree (github.com/R-Jeb/setBfree-fm1): its organ (organ_*.h: the wheels,
setBfree's tapering, leakage, programs and controllers, the scanner, percussion, overdrive, reverb and Leslie) and its
app (dinghy.c) unchanged, but for these changes (every one asserted: if B3 ORGAN's source moved, this stops and says where):

  * dinghy.c's app_main becomes app_init(), and the body of its forever loop app_loop() (a do { } while (0), so a
    `continue` is still "the next pass"); the loop-wide variables become file-level statics (a module's RAM is one region).
  * the delay lines' ORGAN_POOL and gfx.c's .pool land in .bss (a module's RAM is cleared by the host).
  * the battery in the corner goes: a module has no battery reading (the corner stays black).
  * a key asks the host for its note (hb_key_note: TRANSPOSE, PLAY's scale lock; HB_NO_NOTE: the key plays nothing).
  * the loop's MIDI reader becomes midi_in(), which the module's midi() calls too (MIDI on time while the screen is drawn).
  * its `#include "platform.c"` finds b3/platform.c: fm1-dock's (b3_platform.inc copied in, see there).

One b3/ serves both keyboards: dinghy.c has the FM-1's and the SMK-37's code, and b3_module.c's init() reads the host's board and sets b3_smk
(what dinghy.c's #if BOARD_SMK37 chose at build time, a run-time test here: one .dock for the FM-1 and the SMK-37).

Run it again on a new B3 ORGAN:
    modules/b3/take.py ~/src/setBfree-fm1        (B3 ORGAN v0.8.1, e4b0d92)
The whole refresh (this, the version, the build, the catalog, the checks) is modules/b3/refresh.py; REFRESH.md
has the steps, what stops them, and what is left to a person."""
import shutil
import sys
from pathlib import Path

root = Path(sys.argv[1])
src = root / "firmware"
here = Path(__file__).resolve().parent
out = here / "b3"
out.mkdir(exist_ok=True)

for f in ["src/organ_contrib.h", "src/organ_core.h", "src/organ_fx.h", "src/organ_leslie.h", "src/organ_od.h",
          "src/organ_pgm.h", "src/organ_tab.h", "src/organ_logo.h", "src/gfx.c", "gen/felucca_font.h"]:
    shutil.copy(src / f, out / Path(f).name)
for f in ["LICENSE", "LICENSING.md", "README_ORGAN.md", "README_SMK37.md"]:
    shutil.copy(root / f, out / f)

POOL = ' __attribute__((section(".pool")))'
t = (out / "gfx.c").read_text()
assert t.count(POOL) == 1
(out / "gfx.c").write_text(t.replace(POOL, ""))

s = (src / "src/dinghy.c").read_text()


def sub(old, new, count=1):
    global s
    assert s.count(old) == count, (old[:80], s.count(old))
    s = s.replace(old, new)


# --- the memory: the delay lines in .bss (the host clears it)
sub('#define ORGAN_POOL __attribute__((section(".pool")))   /* the reverb and Leslie delay lines: zeroed at boot */',
    '#define ORGAN_POOL                              /* fm1-dock: the delay lines in .bss, which the host clears */')

# --- app_main's variables, file-level; app_main up to its loop is app_init
sub('''static void app_main(void)
{
    struct { uint8_t magic, db[NB], vtype, vup, perc, perc3, fast, soft, les, od, drv, pgm, rev; int8_t oct;
             uint8_t dbl[NB], dbp[2], vlo, keys, chr, lesp[2 * LES_NP], tonp[2 * TON_NP],
             eqp[2 * EQ_NP], eqc[60]; } set;   /* eqc: unused (the first equalizer builds kept the editor's coefficients; the size stays) */   /* les: the Leslie's les_p, low byte first */
    keys_t prev = 0;
    uint32_t k, i, t_change = 0, dirty = 0, t_load = 0, seed = 12345u, saved_key = 0, last_key = 0;
    uint32_t hash[22], drawn_screen = 99, drawn_batt = ~0u, logo_on = 1, logo_drawn = 0, t_input = 0;
    uint8_t held[NKEYS], heldm[NKEYS];
#if BOARD_SMK37
    uint8_t heldx[NKEYS];                       /* the note each key sent to MIDI out */
#endif
#ifdef DINGHY_HOST
    if (getenv("ORGAN_ONE")) organ_two = 0;          /* tests: all the wheels in one call, to compare with the two halves */
#endif
    int32_t oct = 0;
    int set_old;

''', '''/* fm1-dock: app_main's variables, for app_init and app_loop (modules/b3/take.py) */
static struct { uint8_t magic, db[NB], vtype, vup, perc, perc3, fast, soft, les, od, drv, pgm, rev; int8_t oct;
                uint8_t dbl[NB], dbp[2], vlo, keys, chr, lesp[2 * LES_NP], tonp[2 * TON_NP],
                eqp[2 * EQ_NP], eqc[60]; } set;   /* eqc: unused (the first equalizer builds kept the editor's coefficients; the size stays) */   /* les: the Leslie's les_p, low byte first */
static keys_t prev = 0;
static uint32_t k, i, t_change = 0, dirty = 0, t_load = 0, seed = 12345u, saved_key = 0, last_key = 0;
static uint32_t hash[22], drawn_screen = 99, drawn_batt = ~0u, logo_on = 1, logo_drawn = 0, t_input = 0;
static uint8_t held[NKEYS], heldm[NKEYS];
#if BOARD_SMK37
static uint8_t heldx[NKEYS];                    /* the note each key sent to MIDI out */
#endif
static int32_t oct = 0;
static int set_old;
typedef char b3_settings_fit[sizeof set <= 240u ? 1 : -1];   /* the host's settings record holds 240 bytes */

static void app_init(void)                      /* fm1-dock: app_main up to its loop */
{
''')
sub('''    last_key = saved_key = state_key(oct, &i);

    for (;;) {
''', '''    last_key = saved_key = state_key(oct, &i);
}

static void app_loop(void)                      /* fm1-dock: a pass of app_main's loop, from the host's draw() */
{
    do {
''')
assert s.rstrip().endswith("    }\n}"), s[-40:]
s = s.rstrip()[:-len("    }\n}")] + "    } while (0);\n}\n"

# --- MIDI in: the loop's reader as a function of its own, for b3_module.c's midi() too (HB_F_DRAW_MIDI: a note plays while the
# screen is sent, not after it). Everything in it changes values the next pass draws; it draws, loads and saves nothing
a = s.index("        if (midi_in_overflow) {")
e = s.index("\n        }\n        {\n            const uint8_t *sx;", a) + len("\n        }\n")
reader = s[a:e]
assert reader.count("while (midi_get(&st, &d1, &d2))") == 1 and "save" not in reader and "lcd" not in reader
sub(reader, "        midi_in();\n")
sub("        int32_t e, t_enc;\n        uint8_t st, d1, d2;\n", "        int32_t e, t_enc;\n")
sub("static void app_init(void)                      /* fm1-dock: app_main up to its loop */\n",
    "static void midi_in(void)                       /* fm1-dock: the loop's MIDI in, also from the module's midi() while the screen is sent */\n"
    "{\n    uint8_t st, d1, d2;\n" + "".join(x[4:] if x.startswith("    ") else x for x in reader.splitlines(True)) + "}\n\n"
    "static void app_init(void)                      /* fm1-dock: app_main up to its loop */\n")

# --- the battery
sub('''            uint32_t bs = battery_state(), sk, key = state_key(oct, &sk);
            if (bs != drawn_batt && !logo_on) { drawn_batt = bs; draw_battery(bs); }
''', '''            uint32_t sk, key = state_key(oct, &sk);
            (void)draw_battery; (void)drawn_batt;   /* fm1-dock: no battery reading in a module */
''')

# --- a key asks the host for its note (hb_key_note: TRANSPOSE, PLAY's scale lock; HB_NO_NOTE: the key plays nothing).
# One module for both boards: the FM-1's 27 keys are keybed keys 5 .. 31 of the SMK-37's 37 (F3 = 53 either way), and the SMK's
# extras (MIDI out of the keys, the pedal manual two octaves down) run only where b3_smk is set (b3_module.c init)
sub('''#if BOARD_SMK37
                uint32_t note = (uint32_t)(KEY0 + 12 * (oct - (P.keys == 2u ? SMK_PEDAL_OCT : 0)) + (int32_t)k);
                heldx[k] = (uint8_t)(KEY0 + 12 * oct + (int32_t)k);   /* MIDI out: the key as it is, with the octave */
                midi_send(0x90u | SMK_MIDI_CH, heldx[k], fm1_in.key_vel[k] ? fm1_in.key_vel[k] : 100u);
#else
                uint32_t note = (uint32_t)(KEY0 + 12 * oct + (int32_t)k);
#endif
''', '''                uint32_t kvel = fm1_in.key_vel[k] ? fm1_in.key_vel[k] : 100u;
                uint32_t asked = hb_key_note(H, (uint32_t)(KEY0 + 12 * oct + (int32_t)k), k - SMK_KEY_F3, kvel);   /* (the host's key numbers are the FM-1's 27: keybed key 5 is 0) */
                uint32_t drop = b3_smk && P.keys == 2u ? 12u * SMK_PEDAL_OCT : 0u, note;   /* the pedal manual: two octaves down (SMK-37) */
                if (asked == HB_NO_NOTE) { held[k] = 255; continue; }   /* PLAY's arpeggio took the key, or past MIDI's notes */
                note = asked > drop ? asked - drop : 0u;   /* (TRANSPOSE down and OCT -2 can go below: the lowest note, not a wrap) */
                if (b3_smk) {
                    heldx[k] = (uint8_t)asked;  /* MIDI out (SMK-37): the key as it is, with the octave (and TRANSPOSE) */
                    midi_send(0x90u | SMK_MIDI_CH, heldx[k], kvel);
                }
''')
sub('''#if BOARD_SMK37
                midi_send(0x80u | SMK_MIDI_CH, heldx[k], 64u);
#endif
''', '''                if (b3_smk) midi_send(0x80u | SMK_MIDI_CH, heldx[k], 64u);
''')

# --- one module for both boards: what was #if BOARD_SMK37 is a run-time test of b3_smk (b3_platform.inc; init sets it)
sub("#define SMK_ANY BOARD_SMK37 ", "#define SMK_ANY b3_smk ")
sub('''#if BOARD_SMK37                                 /* 37 keys, keybed key 0 = C3 (fm1_in.keys); the FM-1: 27, key 0 = F3 */
#define NKEYS 37u
#define KEY0 48
typedef uint64_t keys_t;
#define KEYS_NOW() ((keys_t)fm1_in.keys)
#else
#define NKEYS 27u
#define KEY0 53
typedef uint32_t keys_t;
#define KEYS_NOW() fm1_in.notes
#endif
''', '''#define NKEYS 37u                               /* 37 keys, keybed key 0 = C3 (fm1_in.keys); the FM-1's 27 are keys 5 .. 31 (F3 .. G5) */
#define KEY0 48
typedef uint64_t keys_t;
#define KEYS_NOW() ((keys_t)fm1_in.keys)
''')
sub("#if BOARD_SMK37\n/* ---- the SMK-37's own controls", "/* ---- the SMK-37's own controls")
sub("#endif\n\n#if BOARD_SMK37\n#define SV_BTN BTN_REC                          /* SEQ REC (the SMK has no SAVE) */\n#else\n#define SV_BTN BTN_SAVE\n#endif\n",
    "\n#define SV_BTN (b3_smk ? BTN_REC : BTN_SAVE)    /* SEQ REC on the SMK (it has no SAVE), SAVE on the FM-1 */\n")
sub('''#if BOARD_SMK37
#define GM_BTN SMK_B_GLOBE                      /* the GLO menu: GLOBE; < > set its row too */
#define GM_LR (1u << BTN_LEFT | 1u << BTN_RIGHT)
#define GM_R (1u << BTN_RIGHT)
#else
#define GM_BTN BTN_GLO
#define GM_LR 0u
#define GM_R 0u
#endif
''', '''#define GM_BTN BTN_GLO                          /* the GLO menu: GLO, the SMK's GLOBE (SMK_B_GLOBE is BTN_GLO); < > set its row too (SMK-37) */
typedef char b3_gm_globe[SMK_B_GLOBE == BTN_GLO ? 1 : -1];
#define GM_LR (b3_smk ? 1u << BTN_LEFT | 1u << BTN_RIGHT : 0u)
#define GM_R (1u << BTN_RIGHT)
''')
sub("#if BOARD_SMK37\nstatic uint8_t heldx[NKEYS];                    /* the note each key sent to MIDI out */\n#endif\n",
    "static uint8_t heldx[NKEYS];                    /* the note each key sent to MIDI out (SMK-37) */\n")
sub("#if BOARD_SMK37\n    smk_pad_events = 1;                         /* the pads are ours (events), not white keys */\n#endif\n",
    "    smk_pad_events = b3_smk;                    /* the pads are ours (events), not white keys */\n")
sub('''#if BOARD_SMK37
            uint32_t pick = b & (1u << BTN_LEFT | 1u << BTN_RIGHT);
            if (pick) { sv_slot = (uint8_t)(UP_FIRST + (sv_slot - UP_FIRST + (pick & 1u << BTN_RIGHT ? 1u : UP_N - 1u)) % UP_N); sv_t = fm1_ms; }
            b &= ~pick;
#endif
''', '''            if (b3_smk) {
                uint32_t pick = b & (1u << BTN_LEFT | 1u << BTN_RIGHT);
                if (pick) { sv_slot = (uint8_t)(UP_FIRST + (sv_slot - UP_FIRST + (pick & 1u << BTN_RIGHT ? 1u : UP_N - 1u)) % UP_N); sv_t = fm1_ms; }
                b &= ~pick;
            }
''')
sub("#if !BOARD_SMK37                                /* (the SMK's: smk_buttons) */\n", "        if (!b3_smk) {                          /* (the SMK's: smk_buttons) */\n")
sub("            if (b & (1u << BTN_PLAY)) P.soft ^= 1u;\n        }\n#endif\n", "            if (b & (1u << BTN_PLAY)) P.soft ^= 1u;\n        }\n        }\n")
sub("#if BOARD_SMK37\n        if ((e = enc_in(ENC_SWELL))", "        if (b3_smk) {\n        if ((e = enc_in(ENC_SWELL))")
sub("            if (logo_on) { logo_on = 0; logo_drawn = 0; drawn_screen = 99; }\n        }\n#else\n        if ((e = enc_in(ENC_PRESETS))",
    "            if (logo_on) { logo_on = 0; logo_drawn = 0; drawn_screen = 99; }\n        }\n        } else {\n        if ((e = enc_in(ENC_PRESETS))")
sub("            organ_program(n);\n        }\n#endif\n        if ((e = enc_in(ENC_KNOB2))", "            organ_program(n);\n        }\n        }\n        if ((e = enc_in(ENC_KNOB2))")
sub('''#if !BOARD_SMK37                                /* (the SMK's keys have no LEDs) */
        for (k = 0; k < 27u; k++)
            fm1_led_key(KEY_LED(k), held[k] != 255);
#endif
''', '''        if (!b3_smk)                            /* (the SMK's keys have no LEDs) */
            for (k = 0; k < 27u; k++)
                fm1_led_key(KEY_LED(k), held[k + SMK_KEY_F3] != 255);
''')
sub("#if !BOARD_SMK37\n        fm1_led_key(BTN_FX, screen == 0", "        if (!b3_smk) {\n        fm1_led_key(BTN_FX, screen == 0")
sub("        fm1_led_key(BTN_REC, P.keys != 0);\n#endif\n", "        fm1_led_key(BTN_REC, P.keys != 0);\n        }\n")
# the SMK's functions are now always compiled; their calls are the ones guarded above. b3_platform.inc no longer
# defines BOARD_SMK37, so any use of it left in the output (#if, #if !, #elif, #ifdef, a ?: ...) would quietly read as 0
# and run the FM-1's branch on an SMK-37: there must be none
assert "BOARD_SMK37" not in s, [l for l in s.splitlines() if "BOARD_SMK37" in l]

(out / "b3.c").write_text("/* fm1-dock: B3 ORGAN's firmware/src/dinghy.c, split by modules/b3/take.py: do not edit */\n" + s)
shutil.copy(here / "b3_platform.inc", out / "platform.c")
print("b3/: taken from", root)
