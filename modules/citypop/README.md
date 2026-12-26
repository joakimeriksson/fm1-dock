# TOKYO TWILIGHT

A Japanese City Pop machine for the FM-1 (an fm1-dock module), made for [Emuwave](https://github.com/Santein/emuwave). Inspired by the Tokyo records of
the early eighties and the gear they were made on (a DX7's electric piano, slap bass, a LinnDrum, chorus on
everything, chords with ninths and thirteenths in them), not any one record.

- **The FM piano**: eight voices, each a carrier and a modulator at RATIO (X0.5 to X14) whose depth (INDEX) falls
  as the note sounds, the way a DX electric piano's brightness does, plus TINE, the high ping on top. Harder keys are
  brighter. LAYER adds two detuned saws under it for brass, strings and pads. ALGORITHM (MPK knob 7) turns INDEX
- **CHORD** (the ARP button cycles it): one key plays MAJ7, MAJ9, MIN7, MIN9, DOM13 or SUS4, strummed upwards
- **The auto bass**: an FM bass under the lowest key you hold, on the steps: ROOT, FUNK, SLAP (thumb and pop),
  WALK, OCTAVE, 3-3-2. SELECT (MPK knob 5) turns the line, TONE its brightness, SNAP its attack
- **The beat**: PLAY starts LinnDrum-style drums: CITY, FUNK, DISCO, SHUFFLE (half time, swung, with ghost
  notes), BALLAD, FUSION (with a tom fill every fourth bar). SCL plays a tom fill. REC is HOLD (latch the chord)
- **Effects**: a stereo chorus and a ping-pong echo in dotted eighths
- **The screen**: a resort at sunset that pans from the villa to the city across the bay while TOKYO drops in,
  TWILIGHT slides after it and シティ・ポップ types itself under them, to a IV-iii-ii-V-I on the piano. Then the
  bay over the panel: the water ripples, the city's windows light up with what you play, the notes rise as light on
  the water, the sun warms on the beat; the steps glow from the sun's gold down to the pool's blue

| Button | Page | KNOB1 | KNOB2 | KNOB3 | KNOB4 |
| --- | --- | --- | --- | --- | --- |
| EDIT | FM PIANO | RATIO | INDEX | TINE | LAYER |
| GLO | FILTER | CUTOFF | RESO | ENV | DECAY (the FM depth's too) |
| ENV | AMP | ATTACK | DECAY | SUSTAIN | RELEASE |
| LFO | AUTO BASS | BASS (0 = off) | LINE | TONE | SNAP |
| FX | FX | CHORUS | ECHO | FEEDBK | VIBRATO |
| SEQ | BEAT | CHORD | TEMPO | DRUMS | KIT |

Twelve sounds on PRESETS: TWILIGHT EP, MIDNIGHT FM, SLAP KING, SUMMER BRASS, STRINGS 1984, GLASS BELL, RESORT PAD,
CITY LIGHTS, SEA BREEZE, TOKYO 1985, CRYSTAL, LATE SHOW; then USER 1-4 (SAVE stores the sound there).
MIDI: CC 1 vibrato, CC 74 cutoff, CC 71 reso, CC 64 hold, CC 7 volume, PC the sound; MIDI clock and start/stop run
the beat.

On the chip it takes 36% of the 240 MHz at worst (eight-note chords with the beat running, on all twelve sounds),
measured in fm1-emu's realistic mode (`FM1_STRICT=1`).

The picture was made with ChatGPT's image generator (`art/citypop_source.png`); `art/make_art.py` brings it down
to 360 x 240 in 16 colours as `citypop_art.h` (43 KB of the module's flash).

The painting and the script that makes `citypop_art.h` of it are in [Emuwave](https://github.com/Santein/emuwave/tree/main/instruments/citypop/art).

Build: `python3 tools/hbmod.py modules/citypop` (-> `build/modules/citypop.dock`). Made for
[Emuwave](https://github.com/Santein/emuwave), where it also plays in the browser and as a Mac app.
