#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""modules/xchord/ from FM1-xchord's own tree (github.com/xrcstrecords/fm1-xchord): its platform-free core
(core/xchord.[ch], core/xc_app.[ch], core/xc_synth.[ch]) and its dock glue (dock/xchord_module.c), unchanged but for EDITS below. The
standalone firmware's parts (firmware/: AMBx's platform, Optimist's BLE stack, Velo's sensing, the fonts) are not
taken: in the dock the chords go out through the host's midi_send, to USB-MIDI and to fm1-dock's own BLUETOOTH.
module.cfg is ours (its first line names the commit taken). Run it again on a new FM1-xchord:
    /usr/bin/python3 -I modules/xchord/take.py ~/src/fm1-xchord        (v0.4.3, 74f5305)
then tools/hbmod.py modules/xchord."""
import shutil
import sys
from pathlib import Path

FILES = {"core/xchord.c": "xchord.c", "core/xchord.h": "xchord.h", "core/xc_app.c": "xc_app.c",
         "core/xc_app.h": "xc_app.h", "core/xc_synth.c": "xc_synth.c", "core/xc_synth.h": "xc_synth.h",
         "dock/xchord_module.c": "xchord_module.c"}

EDITS = {
    'xchord_module.c': [
        ('render, ui, draw, 0, 0, HB_F_SCREEN | HB_F_PANEL, midi};',
         'render, ui, draw, 0, 0,\n           HB_F_SCREEN | HB_F_PANEL | HB_F_DRAW_MIDI, midi};'),
        ('HB_DESC = {HB_ABI, "XCHORD", init,',
         '/* HB_F_DRAW_MIDI: MIDI reaches midi() while the host sends to the screen too: the clock steps the\n * sequencer on time (EXT sync). It draws nothing, loads and saves nothing. */\n#ifndef HB_F_DRAW_MIDI\n#define HB_F_DRAW_MIDI 0u                       /* (an older fm1-dock\'s header) */\n#endif\nHB_DESC = {HB_ABI, "XCHORD", init,'),
    ],
}

if len(sys.argv) != 2:
    raise SystemExit(__doc__)
src = Path(sys.argv[1]).expanduser().resolve()
out = Path(__file__).resolve().parent
for a in FILES:
    if not (src / a).is_file():
        raise SystemExit(f"take: {src / a} missing (is {src} FM1-xchord?)")
for a, b in FILES.items():
    shutil.copyfile(src / a, out / b)

# --- fm1-dock: MIDI on time while the screen is drawn (HB_F_DRAW_MIDI, docs/RESPONSIVE.md)
for f, subs in EDITS.items():
    s = (out / f).read_text()
    for a, b in subs:
        assert s.count(a) == 1, (f, s.count(a), a[:80])
        s = s.replace(a, b)
    (out / f).write_text(s)
print("xchord/: taken from", src)
