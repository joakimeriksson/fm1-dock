# The tracker (modules/lib/tracker.c)

A song of patterns played on a few tracks, a row a 16th note, from the audio interrupt, with its own page to edit it on
the unit. Packs play their parts with it (`modules/lib/pack.c`: BAND, KLINGKLANG); any module can host it too: it
gives the module each note, CC and program change through callbacks, and sends them out over MIDI on each track's
channel.

## What a song is

- **Tracks:** `TR_TRACKS`, each played on a channel the module gives (a pack's parts: its first four).
- **Patterns:** `TR_PATS`, each up to `TR_ROWS` rows (a row a 16th; a pattern's length 1..16 rows).
- **The song:** up to `TR_ORDER` places, each a pattern; PLAY on the song view plays them in order, round and round,
  and the page follows it: the place, the pattern and the row playing (not while REC).
- **A cell:** up to `TR_NOTES` notes (a chord), OFF, or nothing (the note before goes on); a velocity; and `TR_FX`
  FX slots, each a CC (1..127), a program change (`TR_PC`), given before the row's notes, or a repeat (`TR_RPT`):
  the track's notes struck again every value clocks (6 a row) while they last, until the next note, OFF or RPT 0;
  or swing (`TR_SWG`, every track's, from that row): the odd rows late, the value the % of a row pair the even row
  lasts (50 straight .. 75; on MIDI clock in whole clocks, 58 or 67). A song starts straight.
- **Words** (`TR_WORDS` lines, 0 for none): text a pack hands to one part at its start (KLINGKLANG's VOCODER), and
  with `TR_TEXT` each line as written too, for that part's screen (data `'T'` index text after its `'W'`).
- **A setup:** a song's first pattern shorter than `TR_ROWS` with only FX in it (no note) sets the tracks up. It plays in
  time once, when the song starts on the tracker's own clock; by MIDI clock, and each time the song goes round, it takes
  no time: its FX come just before the first bar's.
- **Tempo:** 40..240 BPM, or MIDI clock (any input) while one comes: 6 clocks a row, Start and Stop too.

## Its size, chosen when it is built

Set by `-D` in the module's `cflags` (the same values for `tracker.c` and every file that includes `tracker.h`):

| Macro | Default (a pack's) | |
| --- | --- | --- |
| `TR_TRACKS` | 4 | tracks |
| `TR_PATS` | 16 | patterns |
| `TR_ROWS` | 16 | rows a pattern at most |
| `TR_ORDER` | 128 | places in the song |
| `TR_NOTES` | 3 | notes a cell |
| `TR_FX` | 1 | FX slots a cell |
| `TR_WORDS` | 24 | lines of words (0: none) |
| `TR_TEXT` | 1 | the lines as written too, 24 bytes each (0: none) |
| `TR_MAGIC` | `"PKS2"` | the song's magic: give your own with another layout |

With the defaults the song is the packs' "PKS2" layout, 8024 bytes: 7448, then the lines as written (a song saved
without them, 7448 bytes, and a pack's earlier "PKS1" songs load too). It is
`tr_song_t tr_song`; its size is `sizeof tr_song` (`TR_TRACKS * 6 + ...` bytes a row, more with more FX slots).

## Using it

```c
#include "tracker.h"            /* module.cfg: sources = ../lib/tracker.c (a pack gets it by itself) */

static void t_note(uint32_t tr, uint32_t note, uint32_t vel) { /* audio interrupt: play it (vel 0: let go) */ }
static void t_fx(uint32_t tr, uint32_t cc, uint32_t val)     { /* audio interrupt: a CC, or cc == TR_PC */ }
static const char *t_name(uint32_t tr)                       { return "LEAD"; }
static int t_load(void *p, uint32_t n)        { return H->bank_load(p, n); }   /* 0: loaded, n bytes as saved */
static int t_save(const void *p, uint32_t n)  { return H->bank_save(p, n); }
static const tr_cb_t CB = {t_note, t_fx, 0 /* tick */, t_name, t_load, t_save};

init():    tr_init(H, &CB, channels /* each track's, 0..15 */, top_row /* 0: the whole screen, HB_TOP below the host's */);
           tr_load();                    /* the saved song, else a new one */
render():  tr_begin();                   /* once a block: PLAY / stop from the page (TR_STARTED, TR_STOPPED, TR_OWN) */
           for (done = 0; done < n; done += k) {
               k = tr_step(n - done);    /* the rows due played (your callbacks); frames before the next row */
               ... render k frames ...
           }
midi():    tr_rt(st);                    /* F8 FA FB FC (HB_F_MIDI_RT: in the audio interrupt) */
note():    tr_key(ch, key, vel);         /* on its page: while editing, a key writes the cell */
ui():      tr_ui(ev, arg);               /* on its page */
draw():    tr_flush(); tr_draw(full); tr_flush();   /* its page; what it played out over MIDI */
```

`tr_set_mask(bits)` says which tracks play (a part that did not start: its track is quiet); `tr_run` says it plays;
`tr_stop()` stops it from the audio interrupt (all its notes let go). The callbacks `note` and `fx` come from the audio
interrupt: hand them to the voices there, as the module's own events. `tick` (or 0) is each clock the tracker makes
itself, 24 a beat: a pack gives it to parts with sequencers of their own.

The song in flash: `load` and `save` move `tr_song` whole (`sizeof tr_song`). A song larger than a bank (8176 bytes)
goes over several of the module's banks (`bank_save_n`): the module's callbacks split it. Kept in a module's banks, a
song travels like any preset: `tools/dock.py bank-get NAME -o song.hbk` and `bank-put song.hbk NAME` (only the file's
banks written). The fm1-dock page's Presets box ("Restore from a file") replaces **all** of the module's banks with the
file's: fine for a module that keeps only its song in them, but on one that keeps patches beside the song (VARIA:
patches in banks 1..9, the song in 10..11) it erases the patches. Load VARIA's songs with `bank-put` or the Load song
buttons on [VARIA's page](https://joakimeriksson.github.io/fm1-dock/varia/#install).

## The page

| Control (SMK-37) | | Control (SMK-37) | |
| --- | --- | --- | --- |
| PRESETS (K4) | the row | PLAY (SEQ PLAY) | play / stop (the pattern; on the song view the song) |
| SELECT (K2) | the track (the keys play its channel) | REC | edit: the keys write the cell, then the next row |
| ALGORITHM (K3) | the tempo | FX | OFF in the cell (editing) |
| KNOB1 (K5) | the cell's note(s) +- 1 | EDIT (PARA) | the cell cleared |
| KNOB2 (K6) | its velocity | SEQ | the next row (a rest) |
| KNOB3 (K7) | its FX: the CC number (left from none: PC) | ENV, LFO (CHORD, NOTE REPEAT) | the pattern before, after |
| KNOB4 (K8) | its FX: the value (PC: the program) | ARP | the pattern copied into the next, and there |
| SAVE (BT) | the song to flash | GLO (GLOBE) | the song view: PRESETS the place, SELECT its pattern, KNOB1 its length, FX a place inserted, EDIT one gone |
| SEL (SCALE), `TR_FX` > 1 | the FX slot KNOB3 / KNOB4 edit | | |

In a pack SEL is the pack's own (the next part, the tracker, MIX).
