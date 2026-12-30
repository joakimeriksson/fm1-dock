# ROBOTIQUE

A French-touch robot synth for the FM-1 (an fm1-dock module), made for [Emuwave](https://github.com/Santein/emuwave). Inspired by late-90s Paris filter
house and its robots: the gear those records were made on (a Juno-106, a TB-303, 909 drums, phasers, a cheap
compressor pumping on the kick, talk boxes and vocoders), not any one record.

- **The synth**: six voices (saw, square, PWM, a detuned SUPER saw, a sub), or one with glide (GLIDE above 0)
- **One big filter** over all of it: the filter-house sweep. ALGORITHM (MPK knob 7) turns it on any page
- **The talk box**: three formant filters sweeping U O A E I. SELECT (MPK knob 5) or the mod wheel opens the mouth;
  MOVE makes it talk on each note (ENV), wobble (LFO) or chatter on the steps (STEP)
- **Effects**: drive, a slow phaser, a Juno-style chorus, and PUMP, the side-chain duck on every beat
- **The arpeggio** (ARP button cycles it): UP, OCTAVE (disco octave bass), SEQ (a 16th-note line), STAB (chord stabs)
- **The beat**: PLAY starts a 909-style kick, hats and clap that drive the pump. REC is HOLD (latch the chord)
- **The screen**: a helmet whose LED visor talks (the mouth follows the vowel), shows the voices as bars or scrolls
  the sound's name; a disco floor lights up with the steps. Gold and chrome helmets take turns

**The opening** (about 4.5 s, each time ROBOTIQUE starts; any key, button or knob skips it): a red line wakes up
where the visor will be, the gold helmet comes down with light rays turning behind it while a chord rises out of a
closed filter, the robot says its name (the mouth shapes RO-BO-TI-QUE as the letters appear), the visor turns to a
rainbow wave and the disco floor lights from the middle out, the whole picture holds a moment, then a kick, a white flash, and the synth.

| Button | Page | KNOB1 | KNOB2 | KNOB3 | KNOB4 |
| --- | --- | --- | --- | --- | --- |
| EDIT | OSC | WAVE | DETUNE | SUB | GLIDE (0 = poly) |
| GLO | FILTER | CUTOFF | RESO | ENV | DECAY |
| ENV | AMP | ATTACK | DECAY | SUSTAIN | RELEASE |
| LFO | TALK BOX | TALK | VOWEL | MOVE | RATE |
| FX | FX | PHASER | CHORUS | DRIVE | PUMP |
| SEQ | BEAT | ARP | TEMPO | KICK | PERC |

Thirteen sounds on PRESETS: FILTER DISCO, ROBOT VOX, TALK SOLO, ACID FUNK, OCTAVE DISCO, SEQUENCE 77, DIGI SOLO,
HELMET BRASS, PHASE CHORDS, CRUNCH RIFF, STRINGS 79, PYRAMID, LA BOUCHE; then USER 1-4. SAVE on a factory sound
goes to the first USER slot nothing was saved in (once all four are used, to each in turn, also after a restart); on a USER sound, back to its own slot.
MIDI: CC 1 vowel, CC 74 cutoff, CC 71 reso, CC 64 the sustain pedal (REC's latch is separate), CC 7 volume, PC the sound; MIDI clock and start/stop run the beat.

Build: `python3 tools/hbmod.py modules/robotique` (-> `build/modules/robotique.dock`). It takes up to 39% of the chip
in render() (fm1-emu at 240 MHz with `FM1_STRICT=1`, six SUPER voices with every effect, the beat and the arpeggio). Made for
[Emuwave](https://github.com/Santein/emuwave), where it also plays in the browser and as a Mac app.
