#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""modules/barkep/bark-ep/ from Bark EP's own tree (github.com/areichow/bark-ep, Aaron Reichow; forked from Frodhes by
Leonardo Mirabal): its fm1-dock module (dock/: the entry point, its platform shim and the dock's packed tables, with
their generator) and exactly the files of firmware/ that the module's build reads (the list below is the compiler's
own, from a build with -MD), at the same paths, so that their relative #includes still find each other.
The tables in firmware/gen/ are Bark EP's generated sources (each names its generator in tools/ upstream: the
physical model's parameters, the hammer-contact pulses, the effects' and the drive's tables; the fonts' glyphs from
Inter Tight and Terminus, both SIL OFL 1.1). The only edits are EDITS below:
MIDI taken while the screen is drawn.
Run it again on a new Bark EP:
    modules/barkep/take.py ~/src/bark-ep          (Bark EP v20261206.0, 89acc7d)
then tools/hbmod.py modules/barkep (with no EDITS it is byte for byte the release's .dock, its SHA256SUMS.txt)."""
import shutil
import sys
from pathlib import Path

src = Path(sys.argv[1]).resolve()
out = Path(__file__).resolve().parent / "bark-ep"
FILES = """
dock/bark_ep_module.c dock/bark_ep_dock_hal.h dock/rhodes_dock_tables.h dock/gen_dock_tables.py dock/module.cfg
firmware/gen/aa_font.h firmware/gen/aa_font_v24.h firmware/gen/drive_tables.h firmware/gen/felucca_font.h
firmware/gen/fx_tables.h firmware/gen/pulse_pz.h firmware/gen/rh_drive_mk.h firmware/gen/rh_tone_g.h firmware/gen/rh_top.h
firmware/gen/rhodes_phim.h firmware/gen/rhodes_tables.h firmware/gen/wurli_tables.h
firmware/hal/fm1_cc.h firmware/hal/fm1_flash_map.h firmware/hal/fm1_keep.h
firmware/src/aatext.c firmware/src/arp.c firmware/src/bark-ep.c firmware/src/bark-ep_store.h firmware/src/dly_tape.c
firmware/src/drive.c firmware/src/drv_bhlue.c firmware/src/drv_khlon.c firmware/src/drv_ohcd.c firmware/src/drv_tsh8.c
firmware/src/eng_pages.h firmware/src/engine.c firmware/src/fr_cold.h firmware/src/fx.c firmware/src/fx_eq.c
firmware/src/fxp.h firmware/src/gfx.c firmware/src/keyvel.c firmware/src/keyvel.h firmware/src/notes.c
firmware/src/params.c firmware/src/platform.c firmware/src/presets.c firmware/src/rev_inf.c firmware/src/rev_plate.c
firmware/src/rev_types.c firmware/src/rhodes.c firmware/src/seq.c firmware/src/store.h firmware/src/tempo.c
firmware/src/ui.c
LICENSE LICENSING.md README.md VERSION assets/fonts/OFL-InterTight.txt assets/fonts/Terminus-LICENSE.txt
""".split()

EDITS = {
    'firmware/src/bark-ep.c': [
        ("        while ((src = midi_get_h(&st, &d1, &d2, lat_mid())) != 0) {   /* USB-MIDI and the TRS jack; the MIDI page's\n                                                 * CHANNEL (0 = all) */\n            uint8_t ty = st & 0xF0u;\n            if (ty == 0x80u || ty == 0x90u || (ty == 0xB0u && d1 == 88u)) { midi_note(st, d1, d2); continue; }\n            if (st < 0xF0u && set.midi_ch && (st & 0x0Fu) != set.midi_ch - 1u) continue;\n            if (ty == 0xB0u) midi_cc(d1, d2);\n            else if (ty == 0xE0u) eng_bend_set((int32_t)(d1 & 127u) | (int32_t)(d2 & 127u) << 7);   /* the Rhodes */\n            else if (st >= 0xF8u) {             /* clock and transport, from USB or TRS (CLOCK EXT) */\n                if (tempo_clock(st, (uint32_t)d1 | (uint32_t)d2 << 8, src)) {   /* (d1 d2: the arrival, usb.c /\n                                                 * midi_uart.c; 0: CLOCK INT, or the other source of two) */\n                    if (st == 0xFAu || (st == 0xFBu && !seq_play)) seq_start_ext();   /* Start (again, too) / Continue */\n                    else if (st == 0xFCu && seq_play) seq_stop();                   /* Stop */\n                }\n            }\n            else if (st == 0xF2u) tempo_spp((uint32_t)(d1 & 127u) | (uint32_t)(d2 & 127u) << 7, src);   /* Song Position */\n            else if (ty == 0xC0u) preset_load(preset_of_pc(d1));\n        }\n",
         '        midi_in();\n'),
        ('    uint32_t k, rel, b, lit = 0;\n    int src;\n    uint8_t st, d1, d2;\n', '    uint32_t k, rel, b, lit = 0;\n'),
        ('#ifdef HB_MODULE\nstatic int app_link;',
         "/* MIDI in, all of it: the main loop's, and the fm1-dock module's midi() (also while the host sends to the screen). Draws\n * nothing, loads and saves nothing but for a Program Change, which fm1-dock never hands over within a draw */\nstatic void midi_in(void)\n{\n    uint8_t st, d1, d2;\n    int src;\n    while ((src = midi_get_h(&st, &d1, &d2, lat_mid())) != 0) {   /* USB-MIDI and the TRS jack; the MIDI page's\n                                             * CHANNEL (0 = all) */\n        uint8_t ty = st & 0xF0u;\n        if (ty == 0x80u || ty == 0x90u || (ty == 0xB0u && d1 == 88u)) { midi_note(st, d1, d2); continue; }\n        if (st < 0xF0u && set.midi_ch && (st & 0x0Fu) != set.midi_ch - 1u) continue;\n        if (ty == 0xB0u) midi_cc(d1, d2);\n        else if (ty == 0xE0u) eng_bend_set((int32_t)(d1 & 127u) | (int32_t)(d2 & 127u) << 7);   /* the Rhodes */\n        else if (st >= 0xF8u) {             /* clock and transport, from USB or TRS (CLOCK EXT) */\n            if (tempo_clock(st, (uint32_t)d1 | (uint32_t)d2 << 8, src)) {   /* (d1 d2: the arrival, usb.c /\n                                             * midi_uart.c; 0: CLOCK INT, or the other source of two) */\n                if (st == 0xFAu || (st == 0xFBu && !seq_play)) seq_start_ext();   /* Start (again, too) / Continue */\n                else if (st == 0xFCu && seq_play) seq_stop();                   /* Stop */\n            }\n        }\n        else if (st == 0xF2u) tempo_spp((uint32_t)(d1 & 127u) | (uint32_t)(d2 & 127u) << 7, src);   /* Song Position */\n        else if (ty == 0xC0u) preset_load(preset_of_pc(d1));\n    }\n}\n#ifdef HB_MODULE\nstatic int app_link;"),
    ],
    'dock/bark_ep_module.c': [
        ('static void mod_note(',
         "/* MIDI is played now, not in the main loop's next pass: a whole screen may be drawn before that (HB_F_DRAW_MIDI: the host\n * hands it over while it sends to the screen too). Never within itself */\nstatic void midi_now(uint32_t st, uint32_t d1, uint32_t d2)\n{\n    static uint8_t in;\n    hbf_midi(st, d1, d2);\n    if (in) return;\n    in = 1;\n    midi_in();\n    in = 0;\n}\n\nstatic void mod_note("),
        ('    hbf_midi((vel ? 0x90u : 0x80u) | (ch & 15u), key & 127u, vel & 127u);',
         '    midi_now((vel ? 0x90u : 0x80u) | (ch & 15u), key & 127u, vel & 127u);'),
        ('    hbf_midi(0xB0u | (ch & 15u), num & 127u, val & 127u);',
         '    midi_now(0xB0u | (ch & 15u), num & 127u, val & 127u);'),
        ('{\n    hbf_midi(st, d1, d2);\n}',
         '{\n    midi_now(st, d1, d2);\n}'),
        ('__attribute__((section(".hb_desc"), used))',
         '#ifndef HB_F_DRAW_MIDI\n#define HB_F_DRAW_MIDI 0u                       /* (an older fm1-dock\'s header) */\n#endif\n__attribute__((section(".hb_desc"), used))'),
        ('    .flags = HB_F_SCREEN | HB_F_PANEL | HB_F_MIDI_RT,',
         '    .flags = HB_F_SCREEN | HB_F_PANEL | HB_F_DRAW_MIDI,   /* (MIDI, the clock in its place among the notes) */'),
    ],
}

if out.exists():
    shutil.rmtree(out)
for f in FILES:
    (out / f).parent.mkdir(parents=True, exist_ok=True)
    shutil.copy(src / f, out / f)

# --- fm1-dock: MIDI on time while the screen is drawn (HB_F_DRAW_MIDI, docs/RESPONSIVE.md)
for f, subs in EDITS.items():
    s = (out / f).read_text()
    for a, b in subs:
        assert s.count(a) == 1, (f, s.count(a), a[:80])
        s = s.replace(a, b)
    (out / f).write_text(s)
print("bark-ep/: taken from", src, f"({len(FILES)} files)")
