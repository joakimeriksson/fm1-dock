# GUNGA: plan for Claude Code

GUNGA (Swedish: to rock, to swing) was called GROOVEBOX until 2026-12-29.

Work in a checkout of `joakimeriksson/fm1-dock`. Read `docs/GROOVE.md`, `docs/RULES.md`, `modules/lib/pack.c` and
`firmware/dock/hb_module.h` first. Work on the branch `groove`. Do not push, merge or flash a real FM-1 without asking
Joakim. Report measured numbers, and say plainly what was not run.

## Where it stands

The branch `groove` holds two commits on `d9eac34` (and this plan):

1. `modules/lib/groove.[ch]`: a song of clips, scenes and a chain, beside the tracker (`tracker.c` is untouched).
   `tools/hbk2groove.py` converts VARIA's songs. `tests/groove_test.py` proves both players give the same events.
2. `modules/gunga/`: a pack of ACID1, ARP 2600, POLYMOOG and DUNKA, with a page of scenes
   (`modules/lib/groove_page.[ch]`), turned on by `-DPACK_GROOVE` in `pack.c`.

It has run on a computer only, clean under ASan and UBSan (UBSan's shift check off: ACID1's `fastmath.h` shifts a
negative value). **Not yet:** built with JieLi's toolchain, run in fm1-emu, or run on an FM-1.

ACID1 is a copy from `fm1-dock-mf` main (`c819f2e`). DUNKA (KITBOX there still) is a copy from its unmerged branch `agent/kitbox`
(`7ef65b8`, milestone 2 of 5).

**Since then (2026-12-29):** steps 1 and 2 are done. In fm1-emu the worst block was 73.8 % with the first
song. Step 3 is done too: ACID1 renders on the second core (`-DPACK_CORE1=acid1`, `pack.c`; what its render changes is
kept and put back by `acid1_keep()` / `acid1_put_back()`). With ACID FUNK, in fm1-emu, the worst block went from 73.8 %
to 41.7 % on core 0, with 32.0 % on core 1, and one core, two cores and every job made again give the same samples.
**No real FM-1 has run it**, and fm1-emu says little about what the cores cost each other. Of step 4 the
writing is in `groove.c` with its tests; the page waits for Joakim's say on the buttons. The first song is now ACID
(`make_acid.py`: one 303 line, its filter turned); the others are in `songs/`: `acidfunk` (complete: verse, bridge,
break, end), `bigbeat` (BREAKER) and `first`, the one GUNGA began with. A song's CC 7 on a
pitched track is that track's level (`pack.c`), so that each song has its own balance, and its CC 12 on any track is
that part's DRIVE (0 off); BREAKER uses it. Its worst block in fm1-emu is 33.9 % on core 0 and 32.8 % on core 1.

## Step 1: build, test

- `git fetch origin && git switch groove`. If main has moved, rebase after the tests pass.
- `python3 tests/groove_test.py`
- `tools/hbmod.py modules/gunga`, and `modules/band` and `modules/klingklang` to see that they still build.
- Fix build errors with the smallest change. Note code, data and bss: the limits are 272 KiB each for the file and RAM.

**Done when:** the test passes and all three packs build.

## Step 2: measure in fm1-emu

- Deploy `gunga.dock` into the empty dock in fm1-emu, play its own song all the way through, and take the worst
  render block and any overruns. `modules/varia/load_check.py` shows how this is done here.
- Measure each part alone too. On a computer ACID1 was about 70 % of the pack's load.
- Listen for clipping. The first levels are `PACK_LEVELS` in `modules/gunga/module.cfg`.

**Then stop and show Joakim the numbers.** The fm1-klingklang README puts the device at about 1.5 times the emulator:
- worst block up to about 60 % in the emulator: go to step 4;
- above that: step 3 first.

## Step 3 (only if needed): ACID1 on the second core

- Use the host's `c1_run` / `c1_wait` (read their comment in `hb_module.h`; ATEK303 and VARIA use them).
- A job must stand being run again from its start if `c1_wait` returns -1. ACID1's render changes its state, so keep
  a copy of that state from before the job, or render into a buffer and recover from the copy.
- The job makes no host call but `ticks()`, and has a 2.8 KiB stack. Nothing it touches may be touched meanwhile.
- It must also work with one core (`c1_run` returns 0). Keep BAND and KLINGKLANG as they are.

**Done when:** one core and two cores give the same samples, and the step 2 numbers are taken again.

## Step 4: write clips on the unit

Now the page can only combine clips that exist. Add:
- REC while playing: the keys write into the selected track's note clip, on the nearest row, as overdub;
- a way to clear a clip and to start an empty one.

Mind these:
- **Shared clips:** `gr_uses(id) > 1` means other scenes play it. Copy it to a free id before the first write.
- **Transpose:** take the scene's `semi` and the live transpose off a note before storing it.
- **Drums** (track 5) are stored as `GR_HITS` rows, a bit for each of `gr_song.drum`.
- The audio interrupt reads clips while the main loop writes them: write a row so that a half-written one is harmless.
- A page without `HB_F_PANEL` gets notes through `note()`, not key events.

Ask Joakim about the controls before building the page. Extend `tests/groove_test.py` for each new rule.

## Step 5: a real FM-1

Joakim does this himself. Give him the `.dock`, the measured load, and a short list of what to listen for.

## Later, not now

Delay and reverb sends and a kick duck in `pack.c`; a scale-aware transpose; chance and nudge a step as FX 132 and up;
the groove in VARIA. DUNKA's own sequencer belongs to the module factory (`fm1-dock-mf` issue #24), not to this work.
