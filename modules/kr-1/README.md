# KR-1

Claudio Matsuoka's KR-55-inspired drum machine for fm1-dock
([cmatsuoka/fm1-dock-module-kr-1](https://github.com/cmatsuoka/fm1-dock-module-kr-1), v2, 72d767f, GPL-3.0-only),
on his sound engine [libkrypton](https://github.com/cmatsuoka/libkrypton) (0.4.3, 25c03f8, MIT): twelve analog
drum voices, 16 rhythm groups with A/B/C variations (48 rhythms), intro/fill-in, swing, a six-group volume/pan
mixer and MIDI clock sync. Its controls and its MIDI are in its own README and `docs/` upstream.

- The module's files here are KR-1's `kr-1/` folder with one change: MIDI taken while the screen is drawn (HB_F_DRAW_MIDI, docs/RESPONSIVE.md; every edit asserted in take.py); `krypton/` is libkrypton's `include/`, `src/` and
  `LICENSE` at the commit KR-1's `scripts/vendor-krypton.sh` pins. `module.cfg` is KR-1's with its paths into
  `../vendor/krypton` pointed at `krypton/`. `take.py` makes all of it again from the two checkouts:

      modules/kr-1/take.py ~/src/fm1-dock-module-kr-1 ~/src/libkrypton

- `python3 tools/hbmod.py modules/kr-1` builds `build/modules/kr-1.dock`; without that change it is byte for byte the author's v2 release
  (SHA-256 9dd6ad33...5149278).
- Note triggering from MIDI notes (`KR1_MIDI_IN`) is compiled out, as upstream builds it: the clock and transport
  are followed, notes are not.
- libkrypton's rhythm table (`krypton/src/kr55_tables.c`, `kr55_rom`) is the KR-55's rhythm patterns as the
  author decoded them from the machine's mask ROM. KR-55 and Korg are named only to say what it reconstructs.
