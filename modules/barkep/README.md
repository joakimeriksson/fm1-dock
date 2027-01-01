# BARK-EP

[Bark EP](https://github.com/areichow/bark-ep) by Aaron Reichow (areichow), a fork of Leonardo Mirabal's
[Frodhes](https://github.com/leonardoMirabal/frodhes): physically modelled electric pianos, every note computed from
the instrument's physics (a hammer, a tine or reed, a pickup), no samples. This is its own fm1-dock module
(`dock/` in its tree, `make dock`), with one change: MIDI taken while the screen is drawn (HB_F_DRAW_MIDI, docs/RESPONSIVE.md; every edit asserted in take.py).

- **Six pianos**: four Rhodes (STAGE 77, SUITCASE, EARLY FELT, BELL DYNO) and two Wurlitzers (WURLI 140B, 200A);
  nine voices. The vibraphone and marimba of the standalone firmware are not in the module (`FR_BARS=0`).
- **Effects**: compressor, 3-band EQ, five drive models, a resonant filter, tremolo / touch wah, phaser, chorus, a
  0.74 s digital / analog / tape delay, room / plate / hall / infinite reverb.
- **For playing**: arpeggiator, a looping pattern recorder, chords and scales, the FM-1's keys' velocity (through
  the host's key sensing) and 14-bit MIDI velocity (CC 88, MIDI CA-031).
- **Presets**: 28 factory sounds and 16 user slots. SAVE, pick U01-U16 with PRESETS or K1, SAVE again; the save
  waits for silence. MIDI program change: 0-11 F01-F12, 16-31 U01-U16, 32-46 F17-F31,
  47 or 98 F99 CONTROLLER.
- Its settings and user presets are the dock's bank 0 for BARK-EP, the pattern bank 1.

Its manual: [docs/MANUAL.md](https://github.com/areichow/bark-ep/blob/main/docs/MANUAL.md) upstream.

## Taken from

`areichow/bark-ep` tag `v20261206.0` (89acc7d), by `take.py`: the module's `dock/` and exactly the files of
`firmware/` its build reads (the compiler's own list), at their own paths in `bark-ep/`, with Bark EP's LICENSE,
LICENSING.md and the fonts' licences, and the change above.

    modules/barkep/take.py ~/src/bark-ep && tools/hbmod.py modules/barkep

Without that change the .dock this builds is byte for byte Bark EP's release asset `bark-ep-20261206.0.dock` (SHA-256
`8d37523ec6f3ef966b05c776ed917aa83f139c4da5e36abeb3e56142f1a7163f`, as in the release's SHA256SUMS.txt).

## Size

code 245,092 B, data 628 B, bss 276,136 B (data + bss 276,764 of the module RAM's 278,528 B), .ram_text 14,440 of
16,384 B; the .dock is 265,024 B, 260 KiB of flash in one piece. On an FM-1 with the Standard, Analog or Digital
package that piece has to be the add-on area (296 KiB): it fits only while the area holds at most 36 KiB of other
add-ons; the room below it the built-ins leave is smaller than 260 KiB. With the Empty dock or KLINGKLANG it also fits
in that room.

## Licence

GPL-3.0-only (`bark-ep/LICENSE`, who made what in `bark-ep/LICENSING.md`). The screen's fonts: Inter Tight
(SIL OFL 1.1, `bark-ep/assets/fonts/OFL-InterTight.txt`) and Terminus (SIL OFL 1.1,
`bark-ep/assets/fonts/Terminus-LICENSE.txt`), rendered into `firmware/gen/` by Bark EP's generators. The tables in
`firmware/gen/` are generated from the physical model (each names its generator in Bark EP's `tools/`); no
recordings or samples are in them. "Rhodes" and "Wurlitzer" are their owners' trademarks; Bark EP is an independent
emulation.
