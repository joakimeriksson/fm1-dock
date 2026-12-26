# LA DISCO GIGIQUE

An Italodisco machine for the FM-1 (an fm1-dock module), made for [Emuwave](https://github.com/Santein/emuwave).
Everything a 1983 Italo record needs from one keyboard, after the gear of the time (a Juno-style poly, sequenced
bass, LinnDrum and Simmons drums, the syndrum), not any one record.

- **The synth**: six voices (saw, square, PWM, a detuned SUPER saw, a square an octave below), or one with glide
  (GLIDE above 0), through a resonant low-pass. ALGORITHM (MPK knob 7) turns CUTOFF on any page
- **The AUTO BASS**: a sequenced bass line under the lowest key you hold: OCTAVE, GALLOP, ROLL (sixteenths), OFFBEAT
  (Hi-NRG), WALK, SEQUENZA. SELECT (MPK knob 5) picks the line
- **The arpeggio** (ARP cycles it): UP, DOWN, OCTAVE, STAB (chord stabs)
- **The drums**: PLAY starts them: DISCO, ITALO, HI-NRG, SIMMONS (the electronic toms) and LENTO, with a gated snare
  and a clap. SCL fires the syndrum laser. REC is HOLD (latch the chord)
- **Effects**: a Juno-style stereo chorus, a ping-pong echo in dotted eighths, vibrato
- **The screen**: at power-on a seventies disco logo (a mirror ball drops on its string, LA DISCO slides in in chrome,
  GIGIQUE's bubble letters fall onto a rainbow, a dance floor lights up, the marquee bulbs chase; any key skips it).
  Then a stage: the mirror ball turning over its rays, the voices as rainbow bars, the steps as a floor. Everything
  is drawn in code

| Button | Page | KNOB1 | KNOB2 | KNOB3 | KNOB4 |
| --- | --- | --- | --- | --- | --- |
| EDIT | OSC | WAVE | DETUNE | OCTAVE | GLIDE (0 = poly) |
| GLO | FILTER | CUTOFF | RESO | ENV | DECAY |
| ENV | AMP | ATTACK | DECAY | SUSTAIN | RELEASE |
| LFO | AUTO BASS | BASS (0 = off) | LINE | TONE | SNAP |
| FX | FX | CHORUS | ECHO | FEEDBACK | VIBRATO |
| SEQ | BEAT | ARP | TEMPO | DRUMS | KIT |

Thirteen sounds on PRESETS: GIGI DISCO, HI-NRG, SEQUENZA, SPACE LEAD, STRINGS 83, BRASS STAB, LASER ARP, GALOPPO,
CRISTALLO, NOTTE ROSA, LEAD 1984, AMORE MIO, CAPTAIN; then USER 1-4 (SAVE stores the sound there; edits are kept by
themselves).
MIDI: CC 1 vibrato, CC 74 cutoff, CC 71 reso, CC 64 hold, CC 7 volume, PC the sound; MIDI clock and start/stop run
the drums.

On the chip it takes 40% of the 240 MHz at worst (eight-note chords with the beat running, on all thirteen sounds),
measured in fm1-emu's realistic mode (`FM1_STRICT=1`).

Build: `python3 tools/hbmod.py modules/gigique` (-> `build/modules/gigique.dock`). Made for
[Emuwave](https://github.com/Santein/emuwave), where it also plays in the browser and as a Mac app.
