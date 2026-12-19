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

s = (src / "src/obervave.c").read_text()


def sub(old, new):
    global s
    assert s.count(old) == 1, (old[:70], s.count(old))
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
s = s.replace(POOL, "")
(out / "obervave.c").write_text("/* fm1-dock: OberVave's firmware/src/obervave.c, split by modules/obervave/take.py: do not edit */\n" + s)
shutil.copy(Path(__file__).resolve().parent / "obv_platform.inc", out / "platform.c")
for f in out.iterdir():                         # nothing of the radio in what is taken
    if f.suffix in (".c", ".h"):
        assert not re.search(r'#include "(obv_radio|plat\.h|radio|wifi_|ble_|fm1_wifi|fm1_ble|link)', f.read_text()), f
print("obervave/: taken from", src.parent)
