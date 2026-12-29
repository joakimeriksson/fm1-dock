# KILT

The Highland bagpipes for the FM-1 (an fm1-dock module), made for [Emuwave](https://github.com/Santein/emuwave). It works the way MONK-1 does: one
voice, a character filling the screen, PRESETS picking the character (here, the tartan), ALGORITHM moving the
thing that matters most (here, the WIND), and the knobs coming up over the picture when you touch something.

- **The chanter**: bright and nasal (a narrow pulse through two formants), one note at a time like a real piper:
  the newest key held sounds, and letting go falls back to the key under it. PIPERS (1 to 4) turns it into a
  pipe band in unison, DETUNE spreads them
- **The pipe scale**: SCALE PIPE snaps the keys to the chanter's nine notes in just intonation against the
  drones, with the pipes' flat high G (7/4); FREE plays chromatic. KEY sets the drones' note (A by default)
- **The gracenotes** between notes (ARP cycles them): G, D, E, DOUBLE (doubling), STRIKE, BIRL, or AUTO, which
  picks by the interval. SPEED is how quick they are
- **The drones**: two tenors an octave under the key and the bass two octaves under. They **strike in with a
  groan** when the bag fills and **die with the famous moan** when it empties (GROAN; BAG is how long they last
  after your hands leave the keys). REC holds them on
- **The wind**: WIND (ALGORITHM, MPK knob 7, on any page), the keys' pressure, the mod wheel. Blowing harder
  makes the pipes louder, brighter and sharper, and the pitch wavers. GUSTS blow by themselves with a whoosh,
  and **SELECT is one big gust**
- **The band** (PLAY): a pipe band snare with its buzz rolls, the tenor drum and the bass drum, in MARCH, JIG
  (6/8), STRATH (strathspey), REEL, AIR (a slow air) and RETREAT (3/4). SELECT (MPK knob 5) turns the groove
- **The glen**: a big outdoor reverb, an echo, TONE

**The opening** (about 6 s; any key, button or knob skips it): a red Royal Stewart kilt, close up from the front,
flapping a little. The drones strike in, a snare roll builds, the apron swings open on a bass drum hit, and KILT
bursts out of it in tartan letters while the chanter plays a flourish with its gracenotes. The bag empties with a
moan into the glen.

**The screen**: a Highland glen (loch, castle, heather) with a piper standing in front, seen from the waist down:
the kilt in the preset's tartan with its fringed apron and kilt pin, the sporran, the diced hose with red
flashes, ghillie brogues. The wind blows it. It flutters a little all the time, more the harder you blow, the
sporran jumps on each note, the grass bends, streaks and heather fly past, and a big gust lifts the kilt all the
way to the heart-print boxers while the knees knock.

| Button | Page | KNOB1 | KNOB2 | KNOB3 | KNOB4 |
| --- | --- | --- | --- | --- | --- |
| HOME | PIPES | WIND | REED | GRACE | SPEED |
| EDIT | BAND | PIPERS | DETUNE | SCALE | TUNE |
| LFO | DRONES | DRONES (0 = off) | BASS | KEY | GROAN |
| ENV | ENVELOPE | ATTACK | RELEASE | GLIDE | BAG |
| FX | GLEN | GLEN | SIZE | ECHO | TONE |
| SEQ | DRUMS | DRUMS | TEMPO | SNARE | BASS (bass and tenor drum) |
| GLO | TOUCH | PRESS (pressure into wind) | VELO (a hard key, a gust) | GUSTS | LEVEL |

Twelve presets, each a different tartan and its own pipes: ROYAL STEWART (the classic), BLACK WATCH (four
pipers and a quick march), DRESS STEWART (soft, smallpipe-like), MACLEOD (a loud reel), BUCHANAN (a jig),
HUNTING STEWART (a lament in a big glen), BLUE DOUGLAS (chromatic, in B flat), MACDONALD (a strathspey),
GORDON (a retreat), WALLACE (everything at once, maximum groan), PRIDE OF SCOTS (drones on D), ROSE (pink,
birls, gusty). Then USER 1-4 (SAVE stores the sound there; the tartan goes with it).
MIDI: CC 1 wind, CC 7 volume, CC 64 drone hold, aftertouch the wind, the pitch wheel, PC the sound; MIDI start,
stop and clock run the band.

On the chip: 14% of the FM-1's CPU with one piper, 21% at worst (four pipers and the band), measured in fm1-emu's
realistic mode (`FM1_STRICT=1`). The drones and the reverb run at half rate, and the band pipers are plain saws.

The glen was painted with ChatGPT's image generator (`art/kilt_source.png`); `art/make_art.py` brings it down
to 360 x 240 in 16 colours as `kilt_art.h`. The kilt, the piper and the logo are drawn in code, so every
tartan (its sett, mirrored, woven as a 2/2 twill) works on the kilt.

The painting and the script that makes `kilt_art.h` of it are in [Emuwave](https://github.com/Santein/emuwave/tree/main/instruments/kilt/art).

Build: `python3 tools/hbmod.py modules/kilt` (-> `build/modules/kilt.dock`). Made for
[Emuwave](https://github.com/Santein/emuwave), where it also plays in the browser and as a Mac app.
