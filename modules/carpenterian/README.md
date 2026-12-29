# CARPENTERIAN

A night synthesizer for the FM-1 (an fm1-dock module), made for [Emuwave](https://github.com/Santein/emuwave). Inspired by the horror and action scores of
the late seventies and eighties that one composer made alone at a polysynth: detuned saws and squares through a slow
filter, a piano doubling the top line, and a pulse that never stops, often in 5/4. The gear and the habits, not any
one score: every pattern, preset and the intro's music are its own.

- **The polysynth**: eight voices, two oscillators each (WAVE: SAW, SQUARE, SAW+SQ, or PWM, a breathing pulse beside
  a saw), DETUNE between them, a sine SUB an octave down, and PIANO, a struck bell-piano doubling every note (it
  rings on after a pad's sustain, and its dampers fall when you let go). A resonant four-pole low-pass whose
  envelope swells with the ATTACK; ALGORITHM sweeps CUTOFF from anywhere. DRIFT lets each oscillator wander on its
  own and adds a tape's wow
- **THE PULSE** (LFO page): a mono synth (a saw and a square through their own filter, with the piano's bell on top
  when PIANO is up) playing a pattern under the lowest key you hold: EIGHTHS, SIXTEENS, OCTAVES, 3+2 (eighths
  grouped three and two, low then high), HALFSTEP (the root rocking against the minor second), ARPEGGIO (the keys you
  hold), DRONE, GALLOP. SELECT turns the pattern, TONE its brightness, OCTAVE puts it LOW (a bass), MID or HIGH (the
  piano ostinato)
- **CHORD** (the ARP button cycles it): one key plays an OCTAVE, a FIFTH, MINOR, SUS2 or DREAD (a tritone and a
  minor ninth)
- **The beat**: PLAY starts DMX-style drums in the bar's METER (4/4, 5/4, 6/8): HEART (lub-dub), CLOCK (tick, tock),
  STALK, MARCH (the snare's da, da-da), DRIVE. REC is HOLD (latch the keys)
- **The STINGER** (SCL): a jump scare, a low cluster on a tritone and a minor ninth with a boom, a tom and a crash
  of noise into the hall
- **Effects**: a big dark hall (four combs and two all-passes a side, at half rate, darkened in the loop), a
  ping-pong echo in dotted eighths, a chorus
- **The screen**: CARPENTERIAN comes slowly at you out of the black in the orange of those title cards; the
  stinger hits, the title flashes and rises, and a street at night fades in under it while the camera creeps along
  it in the fog, to a 3+2 piano pulse in 5/4 over A minor, F and E (any key skips it). Then the street over the
  panel, its rows dimmed every other one like a tube: the fog drifts, the notes light it from below like headlights,
  the windows and the lamp glow with what you play, the moon brightens on the beat; the STINGER floods it red and
  tears the tape. The sound's name sits in the corner like a tape deck's display; the bar's steps run in red

| Button | Page | KNOB1 | KNOB2 | KNOB3 | KNOB4 |
| --- | --- | --- | --- | --- | --- |
| EDIT | OSCILLATORS | WAVE | DETUNE | SUB | PIANO |
| GLO | FILTER | CUTOFF | RESO | ENV | DECAY |
| ENV | AMP | ATTACK | DECAY | SUSTAIN | RELEASE |
| LFO | THE PULSE | PULSE (0 = off) | PATTERN | TONE | OCTAVE |
| FX | FX | REVERB | ECHO | CHORUS | DRIFT |
| SEQ | BEAT | TEMPO | METER | DRUMS | KIT |

Twelve sounds on PRESETS: OCTOBER 5/4, NIGHT DRIVE, FOG BANK, ANTARCTIC, PRECINCT, DEAD CITY, SLEEPWALKER, DARK
MATTER, CHROME HEART, THEY WATCH, COLD STAR, LAST SIEGE; then USER 1-4 (SAVE stores the sound there).
MIDI: CC 1 vibrato, CC 74 cutoff, CC 71 reso, CC 64 hold, CC 7 volume, PC the sound; MIDI clock and start/stop run
the beat.

The picture was made with ChatGPT's image generator (`art/night_source.png`); `art/make_art.py` brings it down to
360 x 240 in 16 colours, sets the titles in Optima Bold as 16-level masks and makes the fog's noise tile, all into
`carpenterian_art.h` (about 50 KB of the module's flash).

On the chip it takes 46% of the 240 MHz at worst (eight-note chords with the beat running, on all twelve sounds),
measured in fm1-emu's realistic mode (`FM1_STRICT=1`).

The painting and the script that makes `carpenterian_art.h` of it are in [Emuwave](https://github.com/Santein/emuwave/tree/main/instruments/carpenterian/art).

Build: `python3 tools/hbmod.py modules/carpenterian` (-> `build/modules/carpenterian.dock`). Made for
[Emuwave](https://github.com/Santein/emuwave), where it also plays in the browser and as a Mac app.
