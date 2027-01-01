# XCHORD

A chord and scale MIDI controller for the FM-1, by XRCST ([FM1-xchord](https://github.com/xrcstrecords/fm1-xchord),
GPL-3.0-only; [its manual](https://xrcstrecords.github.io/fm1-xchord/)). The keys light the scale, and every key
plays a chord (complexity, inversion, octave and sus per key) or a single note. A 16-step sequencer with chords or
notes, length, velocity and a CC per step; strum, velocity modes, two CC knob banks, 16 presets and a small preview
sound (EPIANO / DUBSTAB / PAD, OFF by default). Not a synth: what it plays goes out as MIDI.

In the dock the module is FM1-xchord's platform-free core and app (`xchord.c`, `xc_app.c`, `xc_synth.c`, the same
files its standalone firmware builds) and its dock glue (`xchord_module.c`), taken by `take.py` from
v0.4.3 (74f5305) with one change: MIDI taken while the screen is drawn (HB_F_DRAW_MIDI, docs/RESPONSIVE.md; every edit asserted in take.py). The standalone firmware's own parts (AMBx's platform, Optimist's BLE stack, Velo's key sensing,
its fonts) are not in this module:

- **MIDI out** goes through the host's `midi_send`: USB-MIDI, and BLE-MIDI when fm1-dock's own BLUETOOTH add-on is
  there and ON. The module has no radio code of its own, so it cannot clash with BLUETOOTH.
- **MIDI in**: only the clock, Start, Continue and Stop are used (the sequencer's EXT sync); notes and CCs coming in
  are ignored, so a computer echoing XCHORD's notes back makes no loop. MIDI THRU (the TRS jack on to USB and BLE)
  is the host's and goes on as before.
- **LOCAL OFF** hands the keys to the host (single notes on MIDI CH), so XCHORD plays no chords then: leave LOCAL ON.
- The keys' velocity is the dock's key sensing; the screen and every key and button are the module's
  (HB_F_SCREEN | HB_F_PANEL). HOME held 1.5 s opens the dock's list.
- Saves: the settings in the module's record (220 bytes), the 16 presets and the sequence in its first bank
  (2,936 bytes, packed).

`version = 405`: one more than the author's v0.4.3 release `xchord.dock`, for that change.
Without it, built here from v0.4.3 with fm1-dock's tools, the .dock is byte for byte the release's (SHA-256 `1e6c1ab0f09fdc2b
c0b9fa0fc576c550ce4b2428f589521d0c532374737a1311`, the release's SHA256SUMS).

Build: `tools/hbmod.py modules/xchord` (-> `build/modules/xchord.dock`). Again from a newer FM1-xchord:
`/usr/bin/python3 -I modules/xchord/take.py ~/src/fm1-xchord`, then the build and the emulator check.

Checked in fm1-emu (fm1-live) with fm1-dock 1.2's Standard package, deployed as the page does: it starts, the keys
send their chords over USB-MIDI (C4 in C major: C E G; GLO moves the channel, with CC 123 on the old one), KNOB1 on
PERFORMANCE sends its CC, MIDI clock in runs the sequencer (EXT), HOME held opens the list and another module and
back again works, SAVE keeps the preset slot and the settings over a restart. The preview sound: a triad and five
chords at once in each of EPIANO, DUBSTAB and PAD, no clipping (peaks 8,035..9,324 of 32,767), render at worst 7.7 %
of a block with FM1_STRICT. On the SMK-37 Pro build: the middle 27 keys play XCHORD, the outer ten send plain notes
(the host's), and the SMK-37's keys have no LEDs, so the lit scale is on the screen only.
