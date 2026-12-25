#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""modules/barkep/bark-ep/ from Bark EP's own tree (github.com/areichow/bark-ep, Aaron Reichow; forked from Frodhes by
Leonardo Mirabal): its fm1-dock module (dock/: the entry point, its platform shim and the dock's packed tables, with
their generator) and exactly the files of firmware/ that the module's build reads (the list below is the compiler's
own, from a build with -MD), unchanged, at the same paths, so that their relative #includes still find each other.
The tables in firmware/gen/ are Bark EP's generated sources (each names its generator in tools/ upstream: the
physical model's parameters, the hammer-contact pulses, the effects' and the drive's tables; the fonts' glyphs from
Inter Tight and Terminus, both SIL OFL 1.1). No edits: the .dock built from this is byte for byte Bark EP's release.
Run it again on a new Bark EP:
    modules/barkep/take.py ~/src/bark-ep          (Bark EP v20261206.0, 89acc7d)
then tools/hbmod.py modules/barkep, and compare with the release's SHA256SUMS.txt."""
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

if out.exists():
    shutil.rmtree(out)
for f in FILES:
    (out / f).parent.mkdir(parents=True, exist_ok=True)
    shutil.copy(src / f, out / f)
print("bark-ep/: taken from", src, f"({len(FILES)} files)")
