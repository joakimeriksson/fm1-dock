# VARIA

A four-partial virtual-analog synth for fm1-dock, on the M-VAVE FM-1 and the SMK-37, with its own editor on the
unit: four oscillators (partials) a voice, each with its filter, envelopes and two LFOs, a modulation matrix, a step
LFO, unison and SuperSAW, a built-in effect a patch (MFX: drive, phaser, chorus, ensemble, flanger, tremolo, auto-pan,
crush, ring modulator), an arpeggiator and four parts on MIDI channels 1..4, mixed with pans, stereo width, a delay, a
reverb and a kick duck; a drum kit and a tracker. Up to 12 voices on both cores.

**Version 0.4, for feedback.** It plays and saves, but it is new: what sounds wrong, what is hard to find on the
panel, which patches you miss? Open an issue at [joakimeriksson/fm1-dock](https://github.com/joakimeriksson/fm1-dock/issues)
(title "VARIA: ...").

## Install

VARIA is an add-on (`varia.dock`) for fm1-dock **1.1 or later** (the host with the input path: TRANSPOSE, PLAY's
arpeggiator, sequencer and scale lock reach VARIA's keys). On an older host it still plays, without those.

- **VARIA's page:** [joakimeriksson.github.io/fm1-dock/varia/](https://joakimeriksson.github.io/fm1-dock/varia/)
  installs VARIA, sends the public set and loads the demo songs from the browser, and plays the songs. It serves copies
  of `sets/varia-public-64.vaz` and `songs/*.hbk`, `*.mid` from `docs/varia/files/` (`songs/build.sh` copies them).
- **From the page:** [the fm1-dock page](https://joakimeriksson.github.io/fm1-dock/): connect the unit, then drop
  `varia.dock` on the console's **Deploy** (or add it from the catalog once it is there).
- **From a computer:** `uv run --with python-rtmidi tools/dock.py deploy varia.dock` (the unit connected over USB,
  running fm1-dock).

The same `varia.dock` runs on the FM-1 and on the SMK-37 (it asks the host which board it is on).

## Quick start

1. Pick VARIA in the host's list (HOME held). It starts on the **PLAY** page with its first patch.
2. Turn **SELECT** (or PRESETS) for the next patch. KNOB1..4 move cutoff, resonance, attack and release of every
   partial at once.
3. To get the public set of 64 patches onto the unit: `modules/varia/send.py modules/varia/sets/varia-public-64.vaz`
   (see [Sending patches](#sending-patches)).
4. To change a patch: EDIT, ENV, LFO, GLO and MATRIX edit it, SAVE keeps it.

## The pages

| FM-1 | SMK-37 | |
| --- | --- | --- |
| HOME (short), PLAY | PATCH (short), SEQ PLAY | **PLAY**: SELECT or PRESETS the patch; KNOB1..4 cutoff, resonance, attack, release on every partial |
| SEL | SCALE, or KNOB BANK | **SEL**: the partial the pages edit: 1, 2, 3, 4 or ALL (KNOB BANK's LED: one partial); KNOB2 mutes / unmutes it (a mute is not saved) |
| EDIT | PARA | **EDIT**: OSC (form, PW, PWM, SuperSAW detune), OSC 2 (FAT, coarse, fine, gain), **FILTER** (filter or VCF, type, cutoff in Hz, resonance), FILTER 2 (slope, key follow, velocity, highpass), AMP (level, pan, velocity, osc attenuation) |
| EDIT held 0.6 s | PARA held | **MATRIX**: the modulation matrix (below); held again: back to EDIT |
| ENV | CHORD | **ENV**: amp, filter and pitch envelopes (times in seconds, levels, depth, an ADSR switch), the curve drawn |
| LFO | NOTE REPEAT | **LFO**: shape, rate (Hz, or synced to a note value), depths to pitch, cutoff, level and pan, delay, fade, key trigger. ALGORITHM switches LFO1 / LFO2 |
| LFO again | NOTE REPEAT again | the **step editor** (below) |
| GLO | GLOBE | **GLO**: unison (on, size, detune, level), mono / legato / portamento, octave and bend range, the tempo, and how partials 1-2 and 3-4 pair (off, sync, ring, cross-mod); then the **MFX** (two pages) |
| GLO held 0.6 s | GLOBE held | **MFX**: the patch's effect (below); GLO again: MFX 2, then back to UNISON |
| ARP | ARP | **ARP**: the arpeggiator on; again: its page; on its page: off (held 0.6 s: the page). Its LED: on |
| FX | FX | **MULTI**: the four parts (below). FX again: the next page: PATCHES, LEVELS, KEYS |
| SAVE | BT | **SAVE**: the name (KNOB1 the letter's place, KNOB2 the letter, KNOB3 new patch or over the one it came from); SAVE again stores it |
| OCT- / OCT+ | OCTAVE- / + | the keys' octave |
| | < · > | every page in turn |

On every page: KNOB1..4 (the SMK-37's K5..K8) the four values shown, PRESETS (or the page's button again) the next
page, SELECT the partial. Edits are heard at once on held notes.

**FILTER** (EDIT's 3rd and 4th pages) draws the filter's response at its settings, the last note's harmonics as
bars (dim: what the filter takes away; orange: what the resonance lifts), the cutoff in Hz and the slope.

**MATRIX** (EDIT held): four slots a partial, each a source and four rows of destination and amount. KNOB1 the source
(velocity, key, the LFOs, the envelopes, bend, aftertouch, the mod wheel, CCs), KNOB2 the row's destination (pulse
width, pitch, cutoff, resonance, level, pan, the LFOs' depths and rates, SuperSAW detune, FAT ...), KNOB3 the amount,
KNOB4 or ALGORITHM the row; PRESETS or EDIT (short) the next slot. A destination VARIA does not model shows in orange
with `*`: it is kept when the patch is saved, and not heard.

**MFX** (GLO's pages 5 and 6; GLO held 0.6 s goes there): the patch's effect, one a patch, saved with it. KNOB1 the
TYPE, KNOB2..4 its first three values; MFX 2 the rest. A new type starts from its own settings. The picture shows what it
does (the LFO's shape and depth, the drive's curve, the crushed wave). Every part plays its own patch's effect.

| TYPE | MFX (KNOB2..4) | MFX 2 (KNOB1..3) |
| --- | --- | --- |
| THRU | (no effect) | |
| DRIVE | DRIVE (1x .. 45x), TONE (500 Hz .. 20 kHz), LEVEL | CURVE (SOFT, HARD, TUBE), MIX |
| PHASER | RATE, DEPTH (up to 2.5 octaves), RESO | SYNC, MANUAL (its centre, 100 Hz .. 6.4 kHz), MIX |
| CHORUS | RATE, DEPTH (up to 6 ms), MIX | SYNC, DELAY (0.5 .. 15 ms), WIDTH (left / right apart) |
| ENSEMBLE | RATE (the slow sweep), DEPTH, MIX | SHIMMR (a fast 6 Hz wobble), SPREAD (the three taps across) |
| FLANGER | RATE, DEPTH (up to 5 ms), FEEDBK (-63..63) | SYNC, MANUAL (0.1 .. 4.9 ms), MIX |
| TREMOLO | RATE, DEPTH, SHAPE (SIN, TRI, SQR, SAW) | SYNC |
| AUTOPAN | RATE, DEPTH, SHAPE | SYNC |
| CRUSH | BITS (3 .. 16), DOWN (44.1 kHz / 1 .. 48), MIX | TONE |
| RINGMOD | FREQ (20 Hz .. 5 kHz; TRACK on: x 0.125 .. x 7.7 the note), MIX, TRACK | |

RATE is 0.05 .. 20 Hz; SYNC (OFF, 1/64T .. 4 bars) ties it to the tempo instead (GLO's TEMPO; the screen then says
SYNC for RATE). An LFO starts from its beginning with the first note after silence. No delay and no reverb: those are
the dock's EFFECT add-ons (OPTIONS > EFFECT), after VARIA.

**ARP**: MODE (UP, DOWN, UP-DN, UP-DN2, RANDOM, PLAYED, CHORD), OCT 1..4, RATE (1/4 .. 1/32, triplets), GATE; page 2:
SWING, VELO (as played, fixed, accented), HOLD, TEMPO. It follows MIDI clock when one comes (Start restarts it). Its
settings are saved with the patch. VARIA's arp plays part 1 only.

**The step editor** (LFO, then LFO again): the selected partial's LFO as 16 steps. The 16 lowest keys pick a step
(PLAY swaps them back to notes); KNOB1 the step's value, KNOB2 the step count, KNOB3 the rate, KNOB4 the depth to the
target ALGORITHM picks (cutoff, pitch, level, pan); SEQ turns tempo sync on / off. *Step Bass* (OWN 8) is the demo.

## SMK-37

| SMK-37 | |
| --- | --- |
| K5..K8 | KNOB1..4 of the page |
| **4 faders** | by **FADER BANK** (shown bottom right; its LED lit off PAGE): PAGE the four values on this page, PERF cutoff, resonance, attack and release of every partial, MIX the four partials' levels. *Soft takeover*: a fader edits once it meets the value; the screen shows it dim until then |
| KNOB BANK | the partial the pages edit (as SEL) |
| < · > | every page in turn |
| pads | notes (OPTIONS > PADS decides); in the step editor they pick the step (top row 1..8, bottom row 9..16) |
| mod wheel, pitch wheel | CC 1 (a matrix source), the bend |
| the outer keys | play the part the keys play (MULTI's KEYS) |

Over MIDI, CC 70..73 do what the faders do.

## Patches and their numbers

- **OWN 1..9**: VARIA's own, always there: 1 Saw Bass, 2 Warm Pad, 3 Pulse Lead, 4 Super Strings, 5 Sync Sweep,
  6 Glass Bell, 7 Brass Stab, 8 Step Bass, 9 Ring Keys (no MFX: they sound as in 0.1).
- **1..64**: the set in VARIA's flash banks: the patches a computer sent, then the ones saved on the unit. A set sent
  again keeps its numbers (patch 12 is the set's 12th).

SAVE stores the patch being edited: over the one it came from, or (KNOB3) as a new patch after the set's.
The patch picked, the tempo and the MULTI settings are kept when the unit is switched off.

## Sending patches

`modules/varia/send.py` (in this repository; Python 3 with `python-rtmidi`, it uses `tools/dock.py`) sends patches
over USB-MIDI to the unit while VARIA plays:

    uv run --with python-rtmidi modules/varia/send.py modules/varia/sets/varia-public-64.vaz   # the public set
    uv run --with python-rtmidi modules/varia/send.py my-patches/      # every .vap in a folder, as one set (up to 64)
    uv run --with python-rtmidi modules/varia/send.py my-patch.vap     # one patch, added after the set
    modules/varia/send.py modules/varia/sets/varia-public-64.vaz --emu   # in fm1-emu instead (FM1_LIVE: fm1-live)

A `.vaz` is a set (a pack of patches), a `.vap` one patch. A set replaces every patch in the banks; a single patch is
added. [sets/varia-public-64.md](sets/varia-public-64.md) lists the public set: 64 patches made for VARIA. 1..56 are
0.1's set as it was (the same numbers and bytes; no MFX): basses, leads, pads, brass, keys, bells, effects, showcases
for the step LFO and the matrix, and 24 made for the songs (acid lines, basses, stabs, pads, string machines, a
theremin-like lead, wind, sea and space effects). 57..64 show the MFX, one each: Driven Acid, Phased Strings, Ensemble
Strings, Chorus EP, Pan Keys, Gate Pad, Crushed Lead, Ring Bell FX (a VARIA 0.1 plays them dry). `make_mfx_set.py`
keeps 16 more MFX patches beside those 8 (flanged sweeps, tremolo keys, ring-modulated clangs, lo-fi leads...): it
builds all 24 as `build/varia/varia-mfx-24.vaz`, and `--vap DIR` each as a `.vap` to add after the set.

**The format.** A `.vap` is VAP3 from 0.2: VAP2's fields, then the MFX's (type and six values; `tools/vapatch.py`).
VARIA still takes VAP2 and VAP1 files (MFX off). In the banks and a `.vaz` the MFX rides after a patch's record as an
`M` trailer (`tools/vapz.py`), so every set, bank and song made for 0.1 loads and sounds the same (no trailer: no MFX),
and a VARIA 0.1 given a 0.2 set plays it, without the effects.

## Importing tones in the browser

VARIA's page on the site ([docs/varia/import.html](../../docs/varia/import.html), and the section *Import tones* of
the VARIA page) reads your own tone files of the ZEN-Core family, `.svz` and `.b67` tone libraries, in the browser,
and turns their virtual-analog tones (partials built from VA, SuperSAW and noise oscillators) into VARIA patches: play
them on VARIA's engine there (a play button, or the computer's keys), pick up to 64 into a set, and send it to VARIA
over Web MIDI (the port you pick), or save it as a `.vaz` for `send.py`. Partials that play samples and the tones'
effects are left out (the patch's MFX is off: the tone files' effect numbers are not mapped, there being no public
list of them to map from); matrix routes VARIA does not model are shown. Nothing of the files leaves the browser.

The pieces: `docs/varia/svz.js` and `b67.js` (the readers), `vapatch.js` and `vapz.js` (`tools/vapatch.py`'s
layout and `tools/vapz.py`'s packer, byte for byte), `varia.wasm` with `varia-worklet.js` (the audition) and
`import.js` (the page). `node tests/varia_import_test.mjs` checks them without any tone file of anyone's.

## Four parts on MIDI channels 1..4

VARIA plays four parts at once, one on each of MIDI channels 1..4 (notes on other channels play part 1; channel 10 is
the pads'). The 12 voices are shared; each part has its own patch, level and controllers (bend, CCs, sustain).

**MULTI** (FX): PATCHES: KNOB1..4 each part's patch; LEVELS: each part's level; **KEYS**: the part the unit's own
keys play (1..4, marked `*` in the list).

- **The pages edit part 1**, whatever KEYS says: EDIT, ENV, MATRIX and the rest change part 1's patch, VARIA's arp
  and mono are part 1's. Parts 2..4 play their patch as it is saved.
- **KEYS** picks the part the keys play, and the host is told (its *key channel*): PLAY's arpeggiator and sequencer,
  K1..K4 as CCs and the SMK-37's outer keys play that part too. A key held while KEYS changes ends on the part it
  started on.
- MIDI in plays each part on its own channel, whatever KEYS says.

## With PLAY (the host's arpeggiator, sequencer and scale lock)

VARIA asks the host for each key's note, so the host's **TRANSPOSE** and PLAY's **scale lock** reach its keys, and
it gives the host its play entry, so **PLAY's arpeggiator and sequencer play VARIA** (on the KEYS part).

VARIA keeps its own arpeggiator (ARP). The two never play the same notes twice:

- **PLAY's arpeggiator wins.** While it is on, it takes the keys: VARIA's own arp gets nothing from them.
- The notes PLAY plays (its arpeggio, its sequence) go straight to VARIA's voices, never through VARIA's arp.
- With PLAY's arpeggiator off, VARIA's ARP plays the keys (and MIDI in on channel 1) as before.

So: use one arpeggiator at a time. VARIA's ARP has swing, CHORD mode and is saved with each patch; PLAY's works on
every synth, the KEYS part included.

## VARIA DRUMS

A synthesized drum kit beside the synth: 16 instruments, each with 2..6 **types** (different recipes) and 9
parameters, 8 preset kits. No samples: every sound is computed (sines with pitch sweeps, tuned bodies, filtered noise,
six-square metallic oscillators). It does not use VARIA's 12 voices: one voice an instrument, a new hit retriggers it
(the old one fades out in ~1.5 ms, no click); the closed hat chokes the open one. The velocity is the tone as well as
the level: a softer hit's noise band is lower and a kick's click and sweep smaller, so a ghost note is a darker hit,
not a quieter copy. A tone's decay steepens 24 dB down (4 x faster from there): a long kick sounds as long but leaves
no low tail under the next hits.

**Playing it.** MIDI channel 10, and the SMK-37's pads (they send 36..51 on channel 10). Notes 36..51 are one
instrument each, in the pads' order (bottom row 36..43, top row 44..51):

| 36 KICK | 37 RIM | 38 SNARE | 39 CLAP | 40 CLAVE | 41 LO TOM | 42 CL HAT | 43 CONGA |
| --- | --- | --- | --- | --- | --- | --- | --- |
| **44 SHAKER** | **45 MID TOM** | **46 OP HAT** | **47 COWBELL** | **48 HI TOM** | **49 CRASH** | **50 TAMB** | **51 RIDE** |

GM's other drum notes play the nearest instrument (35 kick, 54 tambourine, 56 cowbell, 57 crash, 59 ride, 60..64
conga, 69/70/82 shaker, 75..77 clave). MAP (the DRUMS page) **GM** puts GM's second snare, low tom, pedal hat,
low-mid tom and high tom (40 43 44 47 50) on the snare, the toms and the closed hat instead, for GM drum files.
In the step editor the pads still pick steps (and play nothing). MULTI's KEYS **DRUMS** (5) gives the unit's keys and
PLAY's sequencer to the kit (channel 10; OCT- twice puts 36..51 on the keys). VARIA routes its own keys to the kit
itself, so this works on a host before 1.1 too (one without the key channel: there PLAY's sequencer is not VARIA's).

**The DRUMS page** follows MULTI's pages: **FX** goes PATCHES, LEVELS, KEYS, then the drums' SOUND, SHAPE, MIX, KIT,
and back to PATCHES. With MULTI's KEYS on **DRUMS**, **EDIT** opens it instead of the synth's editor (edit what the
keys play), and EDIT again is its next page. PRESETS also steps the pages; on an SMK-37 `<` `>` reach it after MULTI.
SELECT (or a pad) picks the instrument, SEL the next one, ALGORITHM plays it, KNOB1..4 the page's four values. The pads
light as they are hit. REC is not VARIA's here: it stays the host's record (on the TRACKER page it records the song).

| FM-1 | on the DRUMS page |
| --- | --- |
| FX | the next drum page (KIT: back to MULTI) |
| EDIT | the next drum page (while KEYS is DRUMS) |
| SELECT / SEL | the instrument / the next instrument |
| ALGORITHM | plays the instrument |
| KNOB1..4 | the page's four values |
| PRESETS | the page |

| page | KNOB1 | KNOB2 | KNOB3 | KNOB4 |
| --- | --- | --- | --- | --- |
| SOUND | TYPE | TUNE (semitones) | DECAY | LEVEL |
| SHAPE | CLICK (the click; on the metallic ones the attack) | TONE (the sweep, or the band) | NOISE (noise against tone) | DRIVE |
| MIX | PAN | KIT LV (the kit's level) | CHAR (the kit's bus: compression, then drive and its limiter) | MAP (PADS / GM) |
| KIT | KIT (a preset kit) | LOAD (turn right: the kit over the one edited) | | |

On an SMK-37 the faders (FADER BANK on PAGE) edit SHAPE while the knobs edit SOUND (and SOUND on the other pages):
eight values at once.

**Types:** KICK BOOM, PUNCH, TIGHT, DIST, EDM, DNB · RIM RIM, STICK · SNARE TONAL, SNAPPY, FAT, BREAK, CRACK · CLAP
CLASSC, TIGHT, BIG · CLAVE CLAVE, WOOD · the toms SINE, NOISY, SWEEP · the hats METAL, NOISE, BRIGHT, CRISP · CONGA
CONGA, BONGO · SHAKER
SHAKER, CABASA · COWBELL BELL, METAL · CRASH CRASH, SPLASH, NOISE · TAMB TAMB, JINGLE · RIDE RIDE, BELL.
**Kits:** STANDRD, CLUB, BOOMY, TIGHT, LOFI, ELECTRO, EDM (the EDM kick: a sweep from ~2 kHz onto a
driven sub at A, a BREAK snare with body and crack under a bright clap, bright hats), DNB (for breaks at 160..180 BPM: the DNB kick, a 2 ms click and a fast
drop onto a short sub; the BREAK snare, short bodies and wide noise; CRISP hats).

**CHARACTER** is the kit's bus: a compressor first (it lets each hit's first milliseconds through, then holds the
bodies down: the glue; strongest about 64, easing above where the drive takes over), then the drive into a soft
saturation that is also the bus's limiter (high values crush: LOFI).

The kit as edited is kept with VARIA's settings (written in silence, as they are); a VARIA before the drums leaves
the STANDARD kit. The kit renders on whichever core had more room in the last block, inside VARIA's CPU budget (its
time counts toward shedding, not toward a voice's measured cost); it plays on while a patch loads.

## MIX: pans, sends, delay, reverb, kick duck

One delay and one reverb (SPACE) after the parts, fed by sends, and a duck that pulls the parts down under the kick.
**FX held** (0.6 s) opens MIX; FX steps its pages; HOME back to PLAY. KNOB1..4 are parts 1..4 on the first five pages:

| page | KNOB1..4 |
| --- | --- |
| PANS | each part's pan |
| WIDTH | each part's stereo width (0 as the patch pans it, 90 to begin with), from the next note on |
| DELAY SEND | each part's send to the delay |
| REVERB SEND | each part's send to the reverb |
| KICK DUCK | how far each part ducks under the kick (0 none) |
| DELAY | TIME (a note value at the tempo), FDBK, TONE, LEVEL |
| REVERB | SIZE, DAMP, LEVEL, DRUMS (the kit's send) |

**WIDTH** opens what a patch leaves in the middle: a SuperSAW's outer saws go to the two sides, a unison's stacks
across, two layers of the same waveform one to each side, and a chord's notes a little by their pitch (low left, high
right; not on a mono patch). Low notes stay in the middle (all of it from C3 up, nothing below F#1), and the mono sum
keeps its level.

The reverb: four all-passes smear the input, eight delay lines feed each other (a feedback delay network), two of them
moving slowly. SIZE is its decay (measured with DAMP 50:
0.6 s at 40, 1.3 s at 80, 2.2 s at 120; less DAMP rings longer); it runs at half the rate, as the delay does, through half-band filters.

The delay goes left, right, left (TIME apart). Its line holds 563 ms a side: a TIME longer than that at the tempo (1/4
below 107 BPM) plays half as long, still on the beat, and the page shows what plays in brackets: `(1/8)`.

The way out bends peaks above -2.5 dBFS towards full scale instead of cutting them off.

The mix is kept with VARIA's settings; a song may set it (CCs, above) and gives it back when it stops. What you change on
these pages (or by CC from outside) while a song plays is yours: it stays when the song stops. The delay, the kick's
duck and the synced LFOs take their tempo from a MIDI clock while one comes, else from the song playing, else GLO's TEMPO.

## The TRACKER: songs

fm1-dock's tracker (`modules/lib/tracker.c`, [docs/TRACKER.md](../../docs/TRACKER.md), the one the packs have) plays
VARIA: five tracks, parts 1..4 and the drums (channel 10, up to 3 hits a row), 64 patterns of up to 16 rows (a row a
16th), a song of up to 128 patterns, a cell a note or a chord of 3, OFF, its velocity and two FX (each a CC or a
program change). It plays from the audio interrupt, each row at its place in the block (the 32-frame grid, as the
arp), and goes out over MIDI on the tracks' channels. Its notes are VARIA's parts' own: their patches, levels and
the kit as MULTI and DRUMS have them, which the song may set:

- **program change** on parts 1..4: the part's patch from the set (0..8 OWN 1..9, 9 the set's patch 1, 10 its 2 ...),
  as MULTI's PATCHES; only that part's voices are faded for it (all of them only when the new patch needs more room).
  On the drum track: a kit (0 STANDRD .. 7 DNB). MIDI in's program changes do the same.
- **The kit's settings, on the drum track** (after its program change in the same row): **CC 14** picks the
  instrument (0..15, the pads' order), **CC 20..28** set its TYPE, TUNE, DECAY, CLICK, TONE, NOISE, DRIVE, LEVEL, PAN
  (as the DRUMS page has them), **CC 29** the kit's CHARACTER, **CC 30** its LEVEL. A song can bring its own kit;
  stopping the song gives back the kit it found. `tools/midi2hbk.py --once 14,20,...,30` keeps them as events (each
  on its row) rather than a state restated every bar.
- **The mix** (MIX, below): **CC 10** the part's pan, **CC 93** its WIDTH, **CC 94** its delay send, **CC 91** its reverb send (on the drum
  track: the kit's), **CC 95** how far the kick ducks it; **CC 85** the delay's time (a note value), **CC 86** its
  feedback, **CC 87** the reverb's size. `tools/midi2hbk.py --set TRACK:CC=VALUE,...` puts them in the song's first
  rows.
- **CC 74**: the part's cutoffs moved by (value - 64) x 8 from its patch's, as PLAY's K5 moves them; **CC 7**: its
  level (MULTI's LEVELS). Both from MIDI in too, as the mix's CCs are; on channel 10 a CC is the drums' (the kit's
  settings and its reverb send), not part 1's.
- **RPT** (an FX's number right of PC on KNOB3): a repeat: the track's notes struck again every value clocks (6 a
  row: 3 32nds, 2 32nd triplets, 4 16th triplets) while they last; the next note or OFF ends it, RPT 0 too. A roll
  or a ratchet from one cell; `tools/midi2hbk.py` writes one for evenly repeated notes in the file (`--no-repeat`
  not).
- **SWG** (left of RPT on KNOB3): swing, every track's, from that row on: the odd rows late, the value the % of a row
  pair the even row lasts (50 straight, 58 light, 67 a triplet shuffle, 75 at most). On MIDI clock it moves in whole
  clocks (58 or 67). `tools/midi2hbk.py --swing N` starts the song with it.
- **A song's setup** (its first pattern when that is shorter than 16 rows and holds only FX: patches, levels, the mix)
  is played before bar 1 when PLAY starts the song. By MIDI clock it takes no time (bar 1 is on the Start; a part whose
  patch is still loading comes in a moment late), nor when the song goes round.

A part's notes wait for its patch while a program change loads it (the first note after the change has its new
sound, on time). While a song plays, the page follows it: the pattern playing and its row (not while REC).

**Just playing the song**: PLAY (SEQ PLAY) on VARIA's PLAY page, from the top; again stops it (0.4.2).

**The TRACKER page**: FX after DRUMS' KIT (FX x8 from PLAY); HOME back to PLAY; on the SMK-37 `<` `>` too.

| FM-1 (SMK-37) | |
| --- | --- |
| PLAY (SEQ PLAY) | play / stop: on the song view the song from the top, else the pattern |
| REC | edit: the keys write the cell (a chord: keys within 40 ms), then the next row |
| GLO (GLOBE) | the song view: PRESETS the place, SELECT its pattern, KNOB1 that pattern's length; with REC on, FX a place inserted, EDIT one gone. The page opens on it when there is a song |
| SAVE (BT) | the song to flash (NOT SAVED: it does not fit two banks) |
| PRESETS (K4) / SELECT (K2) | the row / the track (the keys then play its part, or the drums) |
| ALGORITHM (K3) | the tempo |
| KNOB1..4 (K5..K8) | the cell's note(s), velocity, its FX's CC number (left from none: PC) and value |
| SEL (SCALE) | the FX slot KNOB3 and KNOB4 edit (F1, F2) |
| FX / EDIT / SEQ | OFF in the cell / the cell cleared / the next row (a rest) |
| ENV / LFO / ARP | the pattern before / after / copied into the next |

**Songs as files.** A song is kept in VARIA's banks 10 and 11 (its empty cells packed: a 90-second song with drums is
two banks, a sparser one one), apart from the patches' banks, so a set sent never touches it, nor it the patches. It
travels as a `.hbk`: load it with the **Load song** buttons on [VARIA's page](https://joakimeriksson.github.io/fm1-dock/varia/#install)
(or its "Your own .hbk"), or `tools/dock.py bank-put lift-off.hbk VARIA`. Both write only the song's banks; the
patches stay. `tools/dock.py bank-get VARIA -o mine.hbk` keeps one. `tools/midi2hbk.py` makes one from a MIDI
file (channels 1..4 and 10, on the 16th grid, equal bars one pattern; `--pc`, `--level` the parts' setup).

> **Not the dock page's Presets box.** Its "Restore from a file" replaces **all** of VARIA's banks with the file's:
> a song file has only the song, so the patch set in banks 1..9 is erased and has to be sent again
> (`sets/varia-public-64.vaz`, from VARIA's page or `send.py`).

**The demo songs** (`songs/`, they play the public set's patches: send `sets/varia-public-64.vaz` first; a set of
VARIA 0.1's 56 plays the first three only in part, their MFX patches being 57..64):

- **Zero-G Circuit**: big beat, E minor, 136 BPM, 106 s; a driven acid hook (Driven Acid) with accents and slides, a
  Reese-style bass, call-and-response stabs, risers, breaks on the TIGHT kit.
- **Lift Off**: progressive house, 128 BPM, 94 s; the saws' filter moved by CC 74, a chorused electric-piano arpeggio
  (Chorus EP), drums on the CLUB kit.
- **Orbital Tides**: ambient, D minor, 72 BPM, 147 s; phased and ensemble string machines (Phased Strings, Ensemble
  Strings), a gentle sequence, a theremin-like lead, wind, sea and space effects, program changes swapping the sounds
  as it moves, a soft pulse on the LOFI kit.
- **Wide Open**: EDM, A minor, 125 BPM, 130 s, the song of VARIA's demo film: a SuperSAW riff and chords with the filter
  shut between the strokes, an acid line, a sung topline (Vox Lead), WIDTH, the kick duck, delay and reverb, on the EDM
  kit. Its hooks (the riff, the topline, the arpeggio, the acid line) were written with ACE Music V1 Flash, an AI music
  generator, and taken as notes from its scores; none of its audio is used.
- **Phase Shift**: electro, A minor, 120 BPM, 104 s, made to show the effects: a driven acid bass, phased strings, a
  ring-modulated bell, an auto-panned arpeggio, a tremolo-gated pad, a bit-crushed tune and chorused off-beat chords,
  on the ELECTRO kit.

The arrangements are this repository's own; `songs/*.mid` are their sources (`songs/make_phase_shift.py`
and `make_wide_open.py` write theirs), `songs/build.sh` makes the `.hbk` from them with `tools/midi2hbk.py` (a program change in the file becomes
one in its row), `songs/render.py` their audio in the emulator (VARIA's page's MP3s). While a song plays, the synced
LFOs and effects follow its tempo (stopped: GLO's TEMPO again).

The banks are the unit's, nine for every module there together: the public set takes one, a song one or two.

## Known limits

- **CPU and voices.** Up to 12 voices, as many as fit: VARIA measures what a voice of the patch costs and allows as
  many as both cores carry. A 1-partial patch plays 12 (a SuperSAW one too), a 4-partial one about 5, a unison patch
  fewer (its stacks are voices' worth). A chord beyond that steals the oldest notes. The four parts share the same voices and the same budget.
- **Effects: one MFX a patch, and one shared delay and reverb (SPACE).** Each part runs its own patch's MFX (all
  four at once fit: the effects take 1..4 % of core 0 each at 360 MHz). The public set's 1..56 have none (made to
  sound good dry), 57..64 one each. The delay and the reverb are sends, shared by the parts and the kit (MIX).
- **The pages edit part 1 only** (above). Parts 2..4 change patch when nothing of theirs sounds.
- A patch's EQ plays (a patch sent from a computer may have one); the panel does not edit it.

## Feedback

This is 0.2. Tell us what you hear and what you miss: [issues](https://github.com/joakimeriksson/fm1-dock/issues),
with the unit (FM-1, SMK-37 model), the patch and what you did.

## Inside

**Two cores.** Each block's work (the voices, the kit, the delay and reverb) is shared out by what each part of it
took last, the longest first, less for core 0 by what it was behind in the blocks before (USB's interrupts and the main
loop are its); a voice with both pairs of partials or unison shares its work between the cores. A new note is made on
the core that renders it, from the settings of a voice of the same patch when there is one; a released voice below
-54 dB is let go. How many voices a patch gets is measured as it plays (both cores timed every block):
as many as fit 60 % of each core; a new key takes a sounding voice when the lighter core would pass 67 %; a core over
72 % for 8 blocks sheds its oldest voice. The log says what it decided (`dock.py logs`: `varia: limit`, `cost/1000`).
Measured at 360 MHz (`dock.py emu --mhz 360` with `FM1_STRICT=1`), a voice's cost in one core's time: a 1-partial
saw voice ~3 %, a 2-partial one ~6 %, a SuperSAW one ~5 %, a 4-partial one with sync ~19 %.

**The MFX's CPU.** A part with an effect renders its voices into a bus of its own (a lane each); after the cores
join, core 0 adds the lanes' buses, runs the effect and adds it to the mix (`engine/va_mfx.c`, floats, the LFOs and
coefficients every 16 frames). Its time is core 0's: the voices get that much less of core 0 (`limit()` takes a
measured model of each part's effect off core 0's 60 %), and the shedding counts it. Measured at 360 MHz, of core 0's block (`varia: mfx/1000` in the log):
RINGMOD 1.1 %, TREMOLO 1.2 %, CRUSH 1.4 %, AUTOPAN 1.7 %, DRIVE 2.2 %, FLANGER 2.2 %, CHORUS 2.5 %, PHASER 2.6 %,
ENSEMBLE 3.6 %. RAM: a part's effect ~2.3 KiB (its delay line 2 KiB, int16) and its buses 4 KiB. What it costs in voices (12 keys held,
`load_check.py --keys 12 --strict --mhz 360`): a 1- or 2-partial saw patch keeps its 12 with any effect; a 4-partial
one plays 8 with none, 8 with TREMOLO, AUTOPAN, CRUSH or RINGMOD, 7 with DRIVE, PHASER, CHORUS, FLANGER or ENSEMBLE.

**No clicks.** A voice taken for a new note fades out over one block (5.8 ms) first. VARIA hands its settings to the
host so that the flash write (which stops the sound for its time) happens in silence: while anything sounds, the
write is put off.

**Waveforms** are drawn at run time, no wave tables: a patch or a new waveform plays at once. Each is straight
segments or a sine, band-limited where it jumps (a 4-point step for SAW, SQR, SAWPLS and the SuperSAW; polyBLEP when
modulated or synced, and for the others) and where its slope breaks (polyBLAMP), and PW shapes every
one: SAW (towards a triangle), SQR (a pulse), TRI (its peak moves), SIN (a bent phase), RAMP (a slow rise, a quick
fall), SAWPLS (a saw with a pulse mixed in), TRI2 (a triangle clipped into a trapezoid), TRI3 (a triangle folded at its
peaks), SIN2 (a sine with its octave). A SYNC slave's reset is band-limited too. The formulas: `engine/va_engine.c`
(`rt_prepare`, `rt_raw`).

**Tables.** The envelope times, the filters' cutoff and resonance laws, the LFO rates and the rest are made by
formulas: `tools/gen_public_tables.mjs` writes `engine/va_tables_public.h`, each law beside its table.

**The banks.** VARIA's banks 1..9 hold the set as VAZ records (a name and the fields that differ from a neutral
default), banks 10..11 the tracker's song. A set of 64 patches takes about three banks. The flash has nine banks for
every module on the unit together (fm1-dock's bank area): the public set (one bank) and a song (one or two) leave six
or seven for the rest.

**Memory.** The `.dock` is 204 KB of the 272 KiB a deploy can carry (no wave tables: the waveforms are drawn).
RAM: 258 KiB of the module's 272.

## Building

    tools/hbmod.py modules/varia                 # build/modules/varia.dock (JIELI_TOOLCHAIN set)
    ./build.sh --modules varia --only            # a package with it built in, for fm1-emu
    modules/varia/emu_check.py                   # the editor in fm1-emu: every scenario
    modules/varia/load_check.py                  # the CPU: patches and chords at 360 MHz
    modules/varia/wasm/build.sh                  # docs/varia/varia.wasm: the engine for the import page

`wasm/build.sh` needs a clang that targets wasm32 (Homebrew's LLVM, `brew install llvm`: Apple's clang has none) and
a linker for wasm: `$WASM_LD`, LLVM's `wasm-ld`, or Rust's `rust-lld` (any rustup toolchain). The engine is
freestanding (no libc), so the same sources give the same `varia.wasm`.

The engine (`engine/`), its tables' generator (`tools/gen_public_tables.mjs`) and the patch tools (`tools/vapatch.py`,
`tools/vapz.py`) came from va-fm1 (`take.py`); the MFX is VARIA's own (`engine/va_mfx.c`, the MFX fields and
trailer in `tools/vapatch.py` / `tools/vapz.py`, which take.py now leaves alone). `make_presets.py` makes the nine OWN
patches, `make_public_set.py` the public set (57..64 from `make_mfx_set.py`, the MFX patches).
