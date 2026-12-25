#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""modules/obervave/obervave/ from OberVave's own tree (github.com/zvenson/obervave): its app and DSP
unchanged, but for one split: app_main's start becomes app_init(), the body of its forever loop
app_loop() (a do { } while (0), so a `continue` is still "the next pass"), its loop-wide variables
file-level statics; and two things for a module's RAM: its .pool arrays in .bss (a module's RAM is
one region, cleared by the host), the delay's length DLY_MAX and the pre-delay's REV_PRE_N settable (module.cfg); and for fm1-dock's PLAY
(hb_module.h "Keys and notes"), a key of the play layer asks the host for its note (keys_in). Its `#include "platform.c"` finds obervave/platform.c: fm1-dock's (obv_platform.inc
copied in, see there).

4.0's radio is left out, as OberVave's own SMK-37 build leaves it out (OBV_RADIO 0): obv_net.h is taken without
its radio half (Wi-Fi, Ableton Link, Bluetooth MIDI, RTP-MIDI: only the stubs of a build without the radio stay),
no obv_radio.h, nothing of firmware/radio/; the NETWORK page is not reached and SYNC has no LINK. In fm1-dock the
host owns BLE. Also left out, the host has its own: FM-1 Mirror (obv_mirror.h; BIG SCREEN), the backup page
(obv_backup.h; the page's Presets, tools/dock.py bank-get / bank-put), LIGHTS (the LEDs are the host's). SYNC is
AUTO / INT: the host hands a module its clocks as one (USB, the jack, BLE).
The second core (3.8) is the host's (hb_host_t c1_run / c1_wait, obv_platform.inc): a half the host does not take
the job for (core 1 still screened, or held) runs on one core; it takes the reverb at the half rate module.cfg sets
(REV_DIV 2: core 1's rev_chunk as fx_process makes it). And: fm1-dock's OBERVAVE 3 (OberVave 3.0.1) settings are
read (SET_SIZE_30), 1.4's settings are converted in the clipboard's pattern instead of 2.5 KB of RAM of their own.
One module for the FM-1 and the SMK-37 (#127, as B3 ORGAN): OberVave's #if BOARD_SMK37 becomes a run-time test of obv_smk
(init() reads the host's board), so on an SMK-37 its own SMK-37 interface runs (obv_smk.h: the pads as steps, FADER BANK,
< >, the faders, the keys' velocity, the SMK's button names in the hints), without what reads the SMK's hardware itself
(the wheels' calibration, the panel check: the host's).

Run it again on a new OberVave:
    modules/obervave/take.py ~/src/obervave        (OberVave 4.0, f90e541)"""
import re
import shutil
import sys
from pathlib import Path

src = Path(sys.argv[1]) / "firmware"
out = Path(__file__).resolve().parent / "obervave"
out.mkdir(exist_ok=True)
for f in out.iterdir():                         # (what an older OberVave had and this one has not)
    f.unlink()
FILES = ["src/obv_dsp.h", "src/obv_params.h", "src/obv_fx.h", "src/obv_engine.h", "src/obv_seq.h", "src/obv_patches.h",
         "src/obv_ui.h", "src/obv_scale.h", "src/obv_link.h", "src/obv_net.h", "src/cpu_meter.h", "src/gfx.c",
         "gen/felucca_font.h", "gen/obv_tables.h", "gen/obv_splash.h"]
for f in FILES:
    shutil.copy(src / f, out / Path(f).name)
for f in ["LICENSE", "LICENSING.md"]:
    shutil.copy(src.parent / f, out / f)
POOL = ' __attribute__((section(".pool")))'


def edit(f, pairs):
    t = (out / f).read_text()
    for old, new in pairs:
        assert t.count(old) == 1, (f, old[:70], t.count(old))
        t = t.replace(old, new)
    (out / f).write_text(t)


for f in ["obv_seq.h", "obv_fx.h", "gfx.c"]:
    t = (out / f).read_text()
    assert POOL in t, f
    (out / f).write_text(t.replace(POOL, ""))
edit("obv_fx.h", [('#define DLY_MAX 32768u                          /* a side of the delay: 743 ms */',
                   '#ifndef DLY_MAX                                  /* fm1-dock: settable (modules/obervave/take.py) */\n'
                   '#define DLY_MAX 32768u                          /* a side of the delay: 743 ms */\n#endif'),
                  ('#define REV_PRE_N (8192u / REV_DIV)             /* up to 120 ms of pre-delay */',
                   '#ifndef REV_PRE_N                                /* fm1-dock: settable (take.py): PRE-DLY 127 reads 1 + 127 * (41 / REV_DIV) back */\n'
                   '#define REV_PRE_N (8192u / REV_DIV)             /* up to 120 ms of pre-delay */\n#endif')])

# obv_net.h without the radio: its #if OBV_RADIO half goes, the #else's stubs (a build without the radio) stay
t = (out / "obv_net.h").read_text()
a, b = t.index("#if OBV_RADIO\n/* ---- Link's pulses"), t.index("#else\nstatic void al_tick(void) {}")
e = t.index("#endif\n", b)
t = (t[:a] + "/* fm1-dock: no radio (modules/obervave/take.py), the stubs of OberVave's build without it */\n"
     + t[b + len("#else\n"):e] + t[e + len("#endif\n"):])
old = "#if OBV_RADIO\n    nm_tick();\n#endif\n"
assert t.count(old) == 1
(out / "obv_net.h").write_text("/* fm1-dock: OberVave's firmware/src/obv_net.h without the radio (modules/obervave/take.py) */\n"
                               + t.replace(old, ""))

# the second core with the reverb at half its rate (module.cfg REV_DIV 2: no room for the full rate's lines beside the
# rest): core 1's reverb half as fx_process makes it at that rate (a pair in, the output between two ticks), the
# split at either rate, and the half the reverb is late taken off the pre-delay in the reverb's own samples
edit("obv_fx.h", [('''    for (; i < e; i++) {
        rev_tick(rvj_in[i]);
        rvj_wet[2u * i] = rv_yl;
        rvj_wet[2u * i + 1u] = rv_yr;
    }''', '''    for (; i < e; i++) {
#if REV_DIV == 2u                               /* fm1-dock: at half the rate, as fx_process (take.py) */
        int32_t pl = rv_yl, pr = rv_yr, din = rvj_in[i] * 2;
        if (!(fx_odd ^= 1u)) {
            rev_tick((rv_hold + din) >> 2);
            rvj_wet[2u * i] = (pl + rv_yl) >> 1;
            rvj_wet[2u * i + 1u] = (pr + rv_yr) >> 1;
        } else {
            rvj_wet[2u * i] = rv_yl;
            rvj_wet[2u * i + 1u] = rv_yr;
        }
        rv_hold = din;
#else
        rev_tick(rvj_in[i]);
        rvj_wet[2u * i] = rv_yl;
        rvj_wet[2u * i + 1u] = rv_yr;
#endif
    }''')])
# and the host may not take a job (core 1 still being screened, or held after a late one): that half runs on one
# core, the reverb in line, as OberVave does without a second core
edit("obv_engine.h", [("    rvj_mode = REV_DIV == 1u && n == RVJ_N && C1_OK();",
                       "    rvj_mode = n == RVJ_N && C1_OK();         /* (fm1-dock: at REV_DIV 2 too, rev_chunk; take.py) */"),
                      ('''static void c1_half_start(uint32_t n)           /* after fx_block, before the voices */
{
''', '''static uint32_t obv_pre0;                       /* fm1-dock: the pre-delay before the half's (take.py) */
static void c1_half_start(uint32_t n)           /* after fx_block, before the voices */
{
'''), ('''    rev_pre_n = rev_pre_n > n ? rev_pre_n - n : 1u;''', '''    obv_pre0 = rev_pre_n;               /* (fm1-dock: n in the reverb's samples; take.py) */
    rev_pre_n = rev_pre_n > n / REV_DIV ? rev_pre_n - n / REV_DIV : 1u;'''), ('''    vj_out = (uint32_t)C1_RUN(c1_half_job, n);
''', '''    vj_out = (uint32_t)C1_RUN(c1_half_job, n);
    if (!vj_out) { rvj_mode = 0; vj_rev = 0; rev_pre_n = obv_pre0; return; }   /* fm1-dock: not taken: one core (take.py) */
''')])

# --- one module for both boards (#127): OberVave's own SMK-37 interface (obv_smk.h: the pads as steps, FADER BANK, < >,
# the faders, the keys' velocity, the button names) chosen at run time by obv_smk (obv_platform.inc; init() reads the
# host's board), as B3 ORGAN does. What the host does itself on an SMK-37 stays the host's: the wheels (the bend and CC 1
# come as MIDI: obervave_module.c), the outer keys (notes from the host, on from hb_key0), K1 MASTER. obv_smk.h without
# what reads the SMK's hardware: the wheels' calibration (smk_wheel.h), the panel check (KNOB BANK held: the flash, the ADC,
# the pads' raw readings), the host test's dump
shutil.copy(src / "src/obv_smk.h", out / "obv_smk.h")
t = (out / "obv_smk.h").read_text()
a, b = t.index("/* ---- the wheels (also between frames"), t.index("/* ---- the pads' and the extra buttons' lights */")
t = t[:a] + t[b:]
a = t.index("/* ---- KNOB BANK held: the panel check")
t = t[:a] + "/* fm1-dock: no panel check (KNOB BANK held): the hardware it reads is the host's (take.py) */\n"
edit_pairs = [
    ('#include "smk_wheel.h"\n', '/* fm1-dock: one module for both boards, this file only on an SMK-37 (obv_smk; modules/obervave/take.py) */\n'),
    ("        uint32_t v = fm1_in.fader[i];", "        uint32_t v = obv_fader[i];            /* (fm1-dock: CC 70..73 from the host; take.py) */"),
    ("        if (smk_fad_last[i] == 0xFF || fm1_in.frames < 200u) {   /* (the first readings settle) */",
     "        if (smk_fad_last[i] == 0xFF) {          /* (fm1-dock: the host sends a fader once it moves; take.py) */"),
    ('{"CHORUS", "DELAY", "REVERB", "MASTER"}', '{"CHORUS", "DELAY", "REVERB", "VOLUME"}'),
    ('"CHORUS DELAY REVERB MASTER"', '"CHORUS DELAY REVERB VOLUME"'),
    ("            smk_master = (int32_t)(v * 1023u / 127u);   /* MASTER: the level K1 turns (hal/smk_input.h) */",
     "            ctl_cc7 = v;                        /* fm1-dock: the synth's volume, as CC 7 (K1 MASTER is the host's; take.py) */"),
    ("    fm1_led_key(BTN_FADER_BANK, smk_bank != 0u);\n"
     "    fm1_led_key(BTN_KNOB_BANK, fm1_in.buttons >> BTN_KNOB_BANK & 1u);   /* (lit while the panel check is up) */\n"
     "    fm1_led_key(BTN_LEFT, seq_pg[t] > 0u);\n"
     "    fm1_led_key(BTN_RIGHT, seq_pg[t] + 1u < seq_pages(t));\n",
     "    obv_xled(BTN_FADER_BANK, smk_bank != 0u);   /* (fm1-dock: the host's HB_LED_XBTN; take.py) */\n"
     "    obv_xled(BTN_LEFT, seq_pg[t] > 0u);\n"
     "    obv_xled(BTN_RIGHT, seq_pg[t] + 1u < seq_pages(t));\n"),
]
for old, new in edit_pairs:
    assert t.count(old) == 1, ("obv_smk.h", old[:70], t.count(old))
    t = t.replace(old, new)
(out / "obv_smk.h").write_text("/* fm1-dock: OberVave's firmware/src/obv_smk.h, edited by modules/obervave/take.py: do not edit */\n" + t)
# the mod wheel's vibrato (ctl_vib): in every build, 0 on an FM-1
edit("obv_engine.h", [("#if BOARD_SMK37\nstatic volatile int32_t ctl_vib;", "static volatile int32_t ctl_vib;"),
                      ("                /* the SMK-37's mod wheel 0..127: a vibrato from the LFO, up to +-1/2 semitone */\n#endif\n",
                       "                /* the SMK-37's mod wheel 0..127: a vibrato from the LFO, up to +-1/2 semitone */\n"),
                      ("#if BOARD_SMK37\n    p8 += (lfo * ctl_vib) >> 15;                /* the SMK-37's mod wheel: pitch only, gentle */\n#endif\n",
                       "    p8 += (lfo * ctl_vib) >> 15;                /* the SMK-37's mod wheel: pitch only, gentle (0 on an FM-1) */\n")])

s = (src / "src/obervave.c").read_text()


def sub(old, new, n=1):
    global s
    assert s.count(old) == n, (old[:70], s.count(old))
    s = s.replace(old, new)


head = '''static void app_main(void)
{
    uint32_t k, i, t_led = 0, t_scope = 0, t_page = 0, t_hdr = 0, leds_q = 1;
    uint32_t swap_seen = 0, leds_prev = 0xFFFFFFFFu, glow = 0, glow_prev = 0xFFFFFFFFu, t_steps = 0, ticks_seen = 0;
'''
sub(head, '''/* fm1-dock: app_main's loop-wide variables, for app_init and app_loop (modules/obervave/take.py) */
static uint32_t k, i, t_led = 0, t_scope = 0, t_page = 0, t_hdr = 0, leds_q = 1;
static uint32_t swap_seen = 0, leds_prev = 0xFFFFFFFFu, glow = 0, glow_prev = 0xFFFFFFFFu, t_steps = 0, ticks_seen = 0;
static void app_init(void)                      /* fm1-dock: app_main up to its loop */
{
''')
sub('''    ui_splash();
    scope_state = 1;

    for (;;) {
''', '''    ui_splash();
    scope_state = 1;
}

static void app_loop(void)                      /* fm1-dock: a pass of app_main's loop, from the host's draw() */
{
    do {
''')
sub('''            dirty_page = dirty_steps = dirty_hdr = 1;
        }
    }
}

#ifdef OBV_HOST
''', '''            dirty_page = dirty_steps = dirty_hdr = 1;
        }
    } while (0);
}

#ifdef OBV_HOST
''')
# the keys (keys_in): the play layer's note asked of the host (hb_key_note: TRANSPOSE, PLAY; HB_NO_NOTE: the key plays
# nothing, and its key up neither)
sub('''            else {
                midi_send(0x90u | MIDI_OUT_CH, held_key[k], KEY_VEL(k));''', '''            else {                          /* fm1-dock: the note asked of the host (TRANSPOSE, PLAY; take.py) */
                held_key[k] = (uint8_t)hb_key_note(H, held_key[k], k, KEY_VEL(k) ? (uint32_t)KEY_VEL(k) : 1u);
                if (held_key[k] == HB_NO_NOTE) continue;   /* (none: the key plays nothing, its key up neither) */
                midi_send(0x90u | MIDI_OUT_CH, held_key[k], KEY_VEL(k));''')
sub('''            else if (key_step[k] == 0u) {
                midi_send(0x80u | MIDI_OUT_CH, held_key[k], 0);''', '''            else if (key_step[k] == 0u) {
                if (held_key[k] == HB_NO_NOTE) continue;   /* fm1-dock (take.py) */
                midi_send(0x80u | MIDI_OUT_CH, held_key[k], 0);''')

# no radio: no NETWORK page after SETUP, no LINK among SYNC's settings; and SYNC is AUTO / INT (the host's clocks come
# as one: USB, the jack, BLE)
sub("page == PG_SETUP && !BOARD_SMK37 ? PG_NET : PG_GLOBAL;",
    "page == PG_SETUP && OBV_RADIO ? PG_NET : PG_GLOBAL;   /* (fm1-dock: no radio, no NETWORK; take.py) */")
sub('#define NSYNC 5u', '#define NSYNC 2u                                /* fm1-dock: AUTO, INT, one clock from the host (take.py) */')
sub('static const char *const SYNC_TAG[NSYNC] =', 'static const char *const SYNC_TAG[5] =')
sub('static const char *const SYNC_SAY[NSYNC] =', 'static const char *const SYNC_SAY[5] =')
# LIGHTS (SETUP's fourth knob): the host's LEDs have no backlight; the knob is not there, as on OberVave's SMK-37
sub("k[i].present = !(BOARD_SMK37 && i == 3);", "k[i].present = i != 3u;   /* (fm1-dock: no LIGHTS, the LEDs are the host's; take.py) */")
# FM-1 Mirror and the backup page: the host has its own (BIG SCREEN; the page's Presets, tools/dock.py bank-get / -put)
sub('#include "obv_mirror.h"\n', 'static int mirror_poll(void) { return 0; }      /* fm1-dock: no obv_mirror.h, BIG SCREEN is the host\'s (take.py) */\n')
sub('#include "obv_backup.h"                        /* (3.5) the backup page: programs, patterns, settings to a file and back */',
    'static int backup_poll(void) { return 0; }      /* fm1-dock: no obv_backup.h, the host\'s page backs the banks up (take.py) */')
# SETUP's line on the cores: the second core is the host's (its stack is not the module's to read)
sub('''        for (n = 0; n < FM1_C1_STACK_WORDS && _c1_ustack[n] == FM1_C1_MARK; n++) {}   /* its stack: bytes never touched */
        b[0] = 0; scat(b, "2ND "); fmt_u(b + slen(b), ui_c1_pk); ui_c1_pk = 0; scat(b, "US STK "); fmt_u(b + slen(b), 4u * n);
        return b;''', '''        b[0] = 0; scat(b, "2ND "); fmt_u(b + slen(b), ui_c1_pk); ui_c1_pk = 0; scat(b, "US");   /* (fm1-dock: the host's core, its stack not ours; take.py) */
        return b;''')
sub('''    b[0] = 0; scat(b, cpu1_state == CPU1_NOSTART ? "1 CORE: NO START " : "1 CORE: TEST ");
    n = slen(b);
    for (i = 0; i < 8u; i++) b[n + i] = HEX[cpu1_trace_seen >> (28u - 4u * i) & 15u];   /* (how far it came: fm1_cpu1.S) */
    b[n + 8u] = 0;
    return b;''', '''    b[0] = 0; scat(b, "1 CORE");                /* (fm1-dock: the host did not lend it; take.py) */
    (void)HEX; (void)i; (void)n;
    return b;''')
# fm1-dock's OBERVAVE before 4.0 was OberVave 3.0.1: its settings (67 bytes, before 3.4's VIBE LINK) are the start of
# these, the rest set by their own _ok marks, as 3.5's are
sub("#define SET_SIZE_37 ", "#define SET_SIZE_30 ((uint32_t)((uint8_t *)&set.link - (uint8_t *)&set))   /* fm1-dock: 3.0-3.3's (take.py) */\n#define SET_SIZE_37 ")
sub("settings_load(&set, SET_SIZE_35)) || set.version != SET_VERSION)",
    "settings_load(&set, SET_SIZE_35) && settings_load(&set, SET_SIZE_30)) || set.version != SET_VERSION)")
# RAM: 1.4's settings, read once at the start to be converted, in the clipboard's pattern (empty then) instead of 2.5 KB
# of their own
sub('''            static set_v2_t old __attribute__((section(".pool")));
''', '''#define old (*(set_v2_t *)(void *)&clip_pat)    /* fm1-dock: in the clipboard's room, empty at the start (take.py) */
            _Static_assert(sizeof(set_v2_t) <= sizeof clip_pat, "1.4's settings in clip_pat");
''')
sub('''                set_dirty = 1;                  /* (the programs are written first, then these) */
            }
        }
    }
''', '''                set_dirty = 1;                  /* (the programs are written first, then these) */
            }
#undef old
        }
    }
''')

# --- one module for both boards (#127): what OberVave's #if BOARD_SMK37 chose at build time, a run-time test of obv_smk
# (obv_platform.inc; init() sets it from the host's board). The pads, FADER BANK, < >, the faders, the keys' velocity and
# the SMK's printed button names on an SMK-37; on an FM-1 all as before
a = s.index("#if BOARD_SMK37\n/* the SMK-37's step pads (obv_smk.h)")
b = s.index("#endif\n", s.index("#define NM_SAVE \"SAVE\""))
blk = s[a:b]
mid = blk.index("#else\n")
NM = [dict(re.findall(r'#define (NM_[A-Z0-9_]+) ("[^"]*")', part)) for part in (blk[:mid], blk[mid:])]   # SMK, FM-1
assert len(NM[0]) == len(NM[1]) == 12 and NM[0].keys() == NM[1].keys(), NM
s = s[:a] + '''/* fm1-dock: one module for both boards (take.py): the SMK-37's step pads (obv_smk.h), held pads, the velocity a new
 * step gets; a pad held 250 ms shows its step. The keys play with the host's velocity on an SMK-37 (its factory curves), 100
 * on an FM-1. The button and knob names in the hints (NM_*, the SMK's printed ones there) are chosen where they are used */
static uint32_t smk_pads_held, smk_pad_t0, smk_step_vel;
#define SMK_PAD_HELD (obv_smk && smk_pads_held != 0u && fm1_ms - smk_pad_t0 >= 250u)
#define KEY_VEL(k) (obv_smk && obv_kvel[k] ? (uint32_t)obv_kvel[k] : 100u)
#define STEP_NEW_VEL(st) do { if (smk_step_vel) (st)->vel = (uint8_t)smk_step_vel; } while (0)
#define REC_TIE_VEL(t, s0) (obv_smk ? (uint32_t)seq_step(t, s0)->vel : 100u)   /* (SMK: a recorded long note's ties keep the played velocity) */
''' + s[b + len("#endif\n"):]
# the hints' rotation and the sequencer's view hints: built where they are shown (a name differs by board)
sub('''    static const char *const ROT[3][2] = {
#if BOARD_SMK37
        {"PADS ARE STEPS  < >: PAGE", "HOLD " NM_EDIT ": KEYS ERASE"},
#else
        {"HOLD SEQ: KEYS ARE STEPS", "HOLD " NM_EDIT ": KEYS ERASE"},
#endif
''', '''    const char *const ROT[3][2] = {              /* (fm1-dock: by board, take.py) */
        {obv_smk ? "PADS ARE STEPS  < >: PAGE" : "HOLD SEQ: KEYS ARE STEPS", "HOLD " NM_EDIT ": KEYS ERASE"},
''')
sub("static const char *const HINT[NSV] = {NM_ALGO", "const char *const HINT[NSV] = {NM_ALGO")
# every run of string literals with an NM_ name in it: (obv_smk ? the SMK's : the FM-1's)
LIT = r'"(?:[^"\\\n]|\\.)*"|NM_[A-Z0-9_]+\b'
n_nm = 0


def nm_run(m):
    global n_nm
    run = m.group(0)
    if "NM_" not in re.sub(r'"(?:[^"\\\n]|\\.)*"', "", run):
        return run
    n_nm += 1
    parts = re.findall(LIT, run)
    one = ['"' + "".join((NM[w][p] if p.startswith("NM_") else p)[1:-1] for p in parts) + '"' for w in (0, 1)]
    return "(obv_smk ? " + one[0] + " : " + one[1] + ")"


s = re.sub(r'(?:%s)(?:[ \t]*(?:%s))*' % (LIT, LIT), nm_run, s)
assert n_nm == 19 and not re.search(r'\bNM_[A-Z]', s), (n_nm, re.findall(r'.*\bNM_[A-Z].*', s))
# the battery: the host does not read it (fm1_adc_read: -1), on either board; the backlight's LEDs: none (setup_apply)
sub("#if !defined(OBV_HOST) && !BOARD_SMK37\n", "#if !defined(OBV_HOST)                         /* (fm1-dock: either board; take.py) */\n", 2)
sub("#elif BOARD_SMK37\n    a = -1;\n", "")
sub('#if BOARD_SMK37\n#include "obv_smk.h"                            /* the SMK-37\'s pads, outer keys, faders, wheels, < >, FADER BANK */\n#endif\n',
    '#include "obv_smk.h"                            /* the SMK-37\'s pads, faders, < >, FADER BANK (fm1-dock: on an SMK-37 only; take.py) */\n')
sub("#if BOARD_SMK37\n    smk_pad_events = 1;                         /* the pads are OberVave's step pads (obv_smk.h), not notes */\n#endif\n", "")
sub('''#if BOARD_SMK37
        smk_pads(base, &dirty_steps);           /* the step pads, the outer keys */
        if (dirty_steps) dirty_page = 1;
#endif
''', '''        if (obv_smk) {                          /* the step pads (fm1-dock: the outer keys are the host's notes; take.py) */
            smk_pads(base, &dirty_steps);
            if (dirty_steps) dirty_page = 1;
        }
''')
sub('''#if BOARD_SMK37
        smk_buttons(b, &dirty_steps);           /* FADER BANK, < > */
#endif
''', '''        if (obv_smk) smk_buttons(b, &dirty_steps);   /* FADER BANK, < > (fm1-dock: SMK-37; take.py) */
''')
sub('''#if BOARD_SMK37
        smk_faders(&dirty_page, &dirty_hdr, &dirty_tags);
        smk_wheels();
#endif
''', '''        if (obv_smk) smk_faders(&dirty_page, &dirty_hdr, &dirty_tags);   /* (fm1-dock: the wheels come as MIDI; take.py) */
''')
sub('''#if BOARD_SMK37
        smk_leds();                             /* the step pads, FADER BANK, < > */
#endif
''', '''        if (obv_smk) smk_leds();                /* the step pads, FADER BANK, < > (fm1-dock: SMK-37; take.py) */
''')
a = s.index("#if BOARD_SMK37\n        {   /* KNOB BANK held: the panel check owns the screen")
b = s.index("#endif\n", a) + len("#endif\n")
s = s[:a] + "        /* (fm1-dock: no panel check, KNOB BANK held: take.py) */\n" + s[b:]
sub('''#if BOARD_SMK37
            if (smk_overlay_draw(&leds_q)) ;    /* a fader's bar, a bank, a step page */
            else
#endif
''', '''            if (obv_smk && smk_overlay_draw(&leds_q)) ;   /* a fader's bar, a bank, a step page (fm1-dock: SMK-37; take.py) */
            else
''')
# obv_platform.inc defines no BOARD_SMK37: any use of it left would quietly read as 0, the FM-1's branch on an SMK-37
for f in [out / "obv_engine.h", out / "obv_smk.h"]:
    assert "BOARD_SMK37" not in re.sub(r"/\*.*?\*/", "", f.read_text(), flags=re.S), f
assert "BOARD_SMK37" not in re.sub(r"/\*.*?\*/", "", s, flags=re.S), [l for l in s.splitlines() if "BOARD_SMK37" in l]

s = s.replace(POOL, "")
(out / "obervave.c").write_text("/* fm1-dock: OberVave's firmware/src/obervave.c, split by modules/obervave/take.py: do not edit */\n" + s)
shutil.copy(Path(__file__).resolve().parent / "obv_platform.inc", out / "platform.c")
for f in out.iterdir():                         # nothing of the radio in what is taken
    if f.suffix in (".c", ".h"):
        assert not re.search(r'#include "(obv_radio|plat\.h|radio|wifi_|ble_|fm1_wifi|fm1_ble|link)', f.read_text()), f
print("obervave/: taken from", src.parent)
