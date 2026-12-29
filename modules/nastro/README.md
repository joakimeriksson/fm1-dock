# NASTRO

A tape-loop instrument for the FM-1 (an fm1-dock module), made for [Emuwave](https://github.com/Santein/emuwave). A 1970s reel-to-reel deck on a desk in
the afternoon sun: play the little synth, record it into a loop of tape, play over it or layer more on, and let the
tape wear.

- **The synth**: six voices: PIANO (a tine electric piano), FELT, ORGAN, STRINGS, BELL; TONE, ATTACK, RELEASE
- **The loop**: 7.3 s of tape at 14.7 kHz. **REC** starts the first take, **REC** again closes the loop (or **PLAY**),
  then **REC** turns overdub (sound on sound) on and off
- **The wear**: WEAR (ALGORITHM, MPK knob 7, on any page) ages the loop every pass: the top end goes, hiss creeps in,
  the sound drops out here and there. **ARP** is FREEZE: the loop stays as it is
- **The deck**: **PLAY** stops the motor (the tape slows down, and spins back up), **SEQ** plays it backwards,
  **SEL** at half speed; SPEED (SELECT, MPK knob 5) from 25% to 200%, and the joystick an octave either way.
  Wow, flutter, hiss, saturation, a tape echo, AGE (the playback's top end). **LFO** twice erases the tape
- **Pages**: EDIT SOURCE, GLO TAPE, ENV DECK, FX SPACE; twelve presets and four USER slots (SAVE)
- **The screen**: the reels turn at the tape's speed, the packs move from one reel to the other as the loop plays,
  the tape at the heads shows the loop going by and gets dirtier as it wears; a REC lamp, two needle meters, the
  counter. FREEZE turns it sepia. The intro painting was made with ChatGPT's image generator (art/make_art.py)

On the chip: 37% of the audio block at worst, in fm1-emu's strict mode (eight notes held over a loop being recorded).

**Version 4**: SAVE goes on to the next USER slot after a restart too, instead of starting again from USER 1; two sounds
whose names were cut on the screen have shorter ones, CASSETTE ORG and LOFT STRINGS.

**Version 3**: the notes last as long as they should (every decay, attack and release over 30 ms used to come out as
30 ms, so the pianos and the bell were a short pluck); the dropouts really happen, and add up pass after pass; no click
where the loop closes or as recording goes on and off; LFO twice always erases; FREEZE in the first take closes the
loop and keeps it.

The painting and the script that makes `nastro_art.h` of it are in [Emuwave](https://github.com/Santein/emuwave/tree/main/instruments/nastro/art).

Build: `python3 tools/hbmod.py modules/nastro` (-> `build/modules/nastro.dock`). Made for
[Emuwave](https://github.com/Santein/emuwave), where it also plays in the browser and as a Mac app.
