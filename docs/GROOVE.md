# The groove song (modules/lib/groove.c)

Clips, scenes and a chain: a song format and its player for playing live, beside the [tracker](TRACKER.md). The tracker
stays as it is. A module picks the one that suits it in its `module.cfg`; both call the module through `tr_cb_t`, and both
have the same FX numbers, clock, swing and repeats.

| | Tracker (`tracker.c`) | Groove (`groove.c`) |
| --- | --- | --- |
| Made for | writing a song cell by cell | playing parts against each other, live |
| The unit | a pattern: every track, 16 rows | a clip: one track's notes, or its FX, 16 rows |
| The song | an order of patterns | a chain of scenes, with times, mutes and loops |
| The same bass in another key | another pattern | the same clip, another transpose |
| RAM, five tracks | 41,160 bytes (VARIA's 64 patterns) | 17,896 bytes (255 clips, 64 scenes) |
| A page on the unit | writes the cells | plays the scenes (writing a clip: not yet) |

**Status:** GROOVEBOX (`modules/groovebox`) plays it. Everything here has run on a computer only: not built for the FM-1,
not in fm1-emu, its load not measured.

## The format: `gr_song_t` ("GRV1", little endian)

| At | Bytes | |
| --- | --- | --- |
| 0 | 8 | `magic`, `bpm` 40..240, `n_chain` 1..128, `n_loops` 0..4, `vel` 1..127: a row's velocity when it gives none |
| 8 | 16 | `drum`: the notes the hits strike, bit 0 first (0 none) |
| 24 | 4 x 4 | **loops**: `first`, `last` (entries), `times` 1..16 (passes in all), 0. Sorted, never overlapping |
| 40 | 128 x 4 | **chain**: `scene`, `times` 1..16, `mute` (bit t: track t), 0 |
| 552 | 64 x 16 | **scenes**: `note[5]`, `fx[5]` (clip ids, 0 none), `semi[4]` (signed), `len` 1..16 rows, 0 |
| 1576 | 255 x 64 | **clips**, ids 1..255 |

A **note clip** is 16 rows of `n[3], vel`; an **FX clip** 16 rows of two `number, value`. Both read as the tracker's cells
do (`TR_OFF`, `TR_PC`, `TR_RPT`, `TR_SWG`), with two more:

- **Hits** (`GR_HITS`, 254 in `n[0]`): `n[1] | n[2] << 8` has a bit for each of the 16 `drum` notes, so any number of drums
  strike on one row, at the row's velocity.
- **Slide** (`GR_SLD`, FX 131): the row's note is struck before the one held is let go. A mono synth with legato glides
  (ACID1). A slide to the note already held lets it go on.

Velocity 0 is the song's `vel`: 90 in a new one, since ACID1 and KITBOX play 100 and up as an accent; a converted song has
the tracker's 100. A clip does not say which kind it is: the slot naming it does.
The bytes given as 0 are reserved: write 0.

In flash it is packed as VARIA packs its song ("VRZ1": the runs of zeros), over two of the module's banks.

## What plays

- **Transpose** is in semitones, `semi` plus the live one, on tracks 0..3. The drums' notes are instruments, so track 4
  never moves. A note that lands outside 1..127 is not played. OFF is OFF.
- **A note let go is the one that was struck**, whatever the transpose has become since.
- **Mute** silences a track's notes and lets go what it holds. Its FX go on, so its patch and filter are right when it
  comes back.
- **Loops** go from `last` back to `first` until they have made their passes, then on. They count anew the next time.
- **The setup** is the tracker's: a first scene shorter than 16 rows with only FX plays once before bar 1. Starting from
  the middle of the chain sends its FX first.
- **Live:** `gr_queue(scene)`, `gr_queue_song(entry)` and `gr_transpose(semi)` take effect where the scene playing ends;
  `gr_mute(bits)` at once.
- **A scene played alone** from a stop gets the setup's FX first, so it sounds as in the song.

## In a pack, and its page

`cflags = -DPACK_GROOVE` in a pack's `module.cfg` puts the groove where the tracker was (`modules/lib/pack.c`): the part on
channel 10 is track 5, the others tracks 1..4 in their order. `-DGR_DEFAULT_SONG` gives it a first song
(`gr_default_song.h`), `-DPACK_LEVELS=a,b,c...` each part's first level. The song is kept in the pack's banks 1 and 2.

| Control (SMK-37) | |
| --- | --- |
| PRESETS (K4) | the scene; looping scenes, it is the next to play |
| SELECT (K2) / ALGORITHM (K3) | the track, whose part the keys play / the tempo |
| KNOB1, KNOB2 (K5, K6) | the track's note clip, FX clip in this scene |
| KNOB3 (K7) / KNOB4 (K8) | the track's transpose in this scene / the live transpose |
| PLAY / SEQ | play, stop / the song, or scenes round and round |
| GLO (GLOBE) / ARP | this scene next / the track muted, back |
| FX / ENV (CHORD) | the scene copied to a free one / the scene added to the song's end |
| EDIT (PARA) / SAVE (BT) | no mutes, no live transpose / the song to flash |
| SEL (SCALE) | the pack's: the next part, this page, MIX |

## Shared clips

One clip may be in many scenes, and an edit is heard in all of them. An editor should show `gr_uses(id)` and offer a copy
when it is above 1. Recording into a transposed scene must take `semi` (and the live transpose) off each note first.

## Songs from the tracker

    tools/hbk2groove.py modules/varia/songs/lift-off.hbk -o lift-off.grv.hbk

finds equal clips, and phrases equal but for their pitch. `tests/groove_test.py` plays VARIA's five songs through both
players, and 150 songs made at random, on their own clock and by MIDI clock: every note, FX, tick and MIDI message is
the same, on the same frame.

| Song | Note clips | FX clips | Flash, tracker | Flash, groove |
| --- | --- | --- | --- | --- |
| Lift Off | 62 | 45 | 10,460 | 3,913 |
| Orbital Tides | 75 | 93 | 5,757 | 4,991 |
| Phase Shift | 42 | 31 | 9,831 | 2,660 |
| Wide Open | 126 | 68 | 15,806 | 6,802 |
| Zero-G Circuit | 186 | 66 | 13,627 | 11,154 |

Zero-G Circuit takes 252 of the 255 clips.

## Not here yet

Writing a clip on the unit, recording; a clip launched on one track alone; chance, conditions and nudge a step (as new FX numbers, 131 and
up); a transpose that keeps to the scale (now A minor down a third is F minor).
