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
| RAM, five tracks | 41,160 bytes (VARIA's 64 patterns) | 17,880 bytes (255 clips, 64 scenes) |
| A page on the unit | yes | not yet |

**Status:** the format, the player, the converter and a host test. No module uses it yet, and it has not run on an FM-1.

## The format: `gr_song_t` ("GRV1", little endian)

| At | Bytes | |
| --- | --- | --- |
| 0 | 8 | `magic`, `bpm` 40..240, `n_chain` 1..128, `n_loops` 0..4, 0 |
| 8 | 4 x 4 | **loops**: `first`, `last` (entries), `times` 1..16 (passes in all), 0. Sorted, never overlapping |
| 24 | 128 x 4 | **chain**: `scene`, `times` 1..16, `mute` (bit t: track t), 0 |
| 536 | 64 x 16 | **scenes**: `note[5]`, `fx[5]` (clip ids, 0 none), `semi[4]` (signed), `len` 1..16 rows, 0 |
| 1560 | 255 x 64 | **clips**, ids 1..255 |

A **note clip** is 16 rows of `n[3], vel`; an **FX clip** 16 rows of two `number, value`. Both read as the tracker's cells
do (`TR_OFF`, `TR_PC`, `TR_RPT`, `TR_SWG`; velocity 0 is 100). A clip does not say which kind it is: the slot naming it does.
The bytes given as 0 are reserved: write 0.

In flash it is packed as VARIA packs its song ("VRZ1": the runs of zeros), over the module's banks 10 and 11.

## What plays

- **Transpose** is in semitones, `semi` plus the live one, on tracks 0..3. The drums' notes are instruments, so track 4
  never moves. A note that lands outside 1..127 is not played. OFF is OFF.
- **A note let go is the one that was struck**, whatever the transpose has become since.
- **Mute** silences a track's notes and lets go what it holds. Its FX go on, so its patch and filter are right when it
  comes back.
- **Loops** go from `last` back to `first` until they have made their passes, then on. They count anew the next time.
- **The setup** is the tracker's: a first scene shorter than 16 rows with only FX plays once before bar 1. Starting from
  the middle of the chain sends its FX first.
- **Live:** `gr_queue(scene)` and `gr_transpose(semi)` take effect where the scene playing ends.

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
| Lift Off | 62 | 45 | 10,460 | 3,894 |
| Orbital Tides | 75 | 93 | 5,757 | 4,972 |
| Phase Shift | 42 | 31 | 9,831 | 2,641 |
| Wide Open | 126 | 68 | 15,806 | 6,783 |
| Zero-G Circuit | 186 | 66 | 13,627 | 11,135 |

Zero-G Circuit takes 252 of the 255 clips.

## Not here yet

A page; recording; a clip launched on one track alone; chance, conditions and nudge a step (as new FX numbers, 131 and
up); a transpose that keeps to the scale (now A minor down a third is F minor).
