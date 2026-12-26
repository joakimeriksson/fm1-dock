# COSMIQUE

A space disco machine for the FM-1 (an fm1-dock module), made for [Emuwave](https://github.com/Santein/emuwave). Inspired by the late-seventies records
that put a string machine, a sequenced octave bass and a whistling lead synth over a four-on-the-floor kick and sent
it all into orbit. The gear and the habits, not any one record: every pattern, preset and the intro's music are its own.

- **The orchestra**: eight voices, WAVE: STRINGS (a divide-down string machine, two detuned saws), BRASS (a saw and
  a square, with a filter that swells), GLASS (an FM crystal, a carrier and its twin on a modulator at 3.5) or VOX (a
  breathing pulse choir). OCTAVE adds a 16' saw, a 4' saw or both. ENSEMBLE is the string machine's chorus, three
  taps swinging 120 degrees apart. A resonant four-pole low-pass; ALGORITHM sweeps CUTOFF from anywhere
- **THE LEAD** (LFO page): a mono FM whistle that sings the top key you hold, over the orchestra. GLIDE between
  notes, a VIBRATO that comes in late, TONE from a pure whistle to a reed
- **THE BASS** (ENV page): a saw and a square through their own filter, playing a LINE under the lowest key you
  hold: OCTAVES, SEQUENCE (root, octave, fifth, octave in sixteenths), GALLOP, OFFBEAT, ORBIT (the keys you hold, up
  two octaves), PEDAL. SELECT turns the line, TONE its brightness, DECAY how long each note rings
- **STARS** (SEQ page): a bell that twinkles the notes you hold two octaves up, on random sixteenths, panned
- **CHORD** (the ARP button cycles it): one key plays an OCTAVE, a FIFTH, MIN7, MAJ7 or SUS4. REC is HOLD
- **The beat**: PLAY starts the drums: GALAXY (four on the floor, the open hat on the off-beat, a syndrum fill every
  fourth bar), HUSTLE, SYNDRUM (the pew on every off-beat), STARSHIP, SLOW
- **LIFTOFF** (SCL): a riser of noise climbing for 1.6 s into a boom, a laser and a crash
- **Space** (FX page): a big hall, a ping-pong echo in dotted eighths (the lead, the stars and the syndrums go into
  it), and a four-stage phaser on the orchestra with its SWEEP rate
- **The screen**: the stars rush past, COSMIQUE comes at you in chrome over a riser, and at the boom a space disco
  fades in under it, to the machine's own four bars (A minor, F, G, E minor, the lead singing on top; any key skips
  it). Then the painting over the panel: the stars drift by, the floor lights up under the notes in the bar's colour,
  the neon pulses and the mirror ball flashes on the kick, STARS sparkle; LIFTOFF shakes it and the stars go to warp

| Button | Page | KNOB1 | KNOB2 | KNOB3 | KNOB4 |
| --- | --- | --- | --- | --- | --- |
| EDIT | ORCHESTRA | WAVE | DETUNE | OCTAVE | ENSEMBLE |
| GLO | SHAPE | CUTOFF | RESO | ATTACK | RELEASE |
| ENV | THE BASS | BASS (0 = off) | LINE | TONE | DECAY |
| LFO | THE LEAD | LEAD (0 = off) | GLIDE | VIBRATO | TONE |
| FX | SPACE | REVERB | ECHO | PHASER | SWEEP |
| SEQ | BEAT | TEMPO | DRUMS | KIT | STARS |

Twelve sounds on PRESETS: MAGIC ORBIT, STARSHIP, NEBULA, COSMO HUSTLE, ZERO GRAVITY, LASER LOVE, SATELLITE, LUNAR
DANCE, ANDROMEDA, ION DRIVE, SUPERNOVA, DEEP SPACE; then USER 1-4 (SAVE stores the sound there).
MIDI: CC 1 vibrato, CC 74 cutoff, CC 71 reso, CC 64 hold, CC 7 volume, PC the sound; MIDI clock and start/stop run
the beat.

The picture was made with ChatGPT's image generator (`art/space_source.png`); `art/make_art.py` brings it down to
360 x 240 in 16 colours and sets the titles in Futura Condensed ExtraBold as 16-level masks, all into
`cosmique_art.h` (about 48 KB of the module's flash).

On the chip it takes 46% of the 240 MHz at worst (eight-note chords with the beat running, on all twelve sounds),
measured in fm1-emu's realistic mode (`FM1_STRICT=1`).

The painting and the script that makes `cosmique_art.h` of it are in [Emuwave](https://github.com/Santein/emuwave/tree/main/instruments/cosmique/art).

Build: `python3 tools/hbmod.py modules/cosmique` (-> `build/modules/cosmique.dock`). Made for
[Emuwave](https://github.com/Santein/emuwave), where it also plays in the browser and as a Mac app.
