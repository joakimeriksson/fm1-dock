# A synth that answers at once

A checklist for every synth or port that comes to fm1-dock, and for every change to one. It is what we learned from
measuring 40 synths in December 2026: 39 played notes late, by 17 to 318 ms, when a sequencer played them while a knob
turned or a page changed. When you find a new cause, add it here.

## Why notes come late

The screen is slow: 77 ms for all of it. A synth's `draw()` runs in the main loop, and so does MIDI in. What arrives
while the screen is drawn waits, then comes out in a bunch. The sound itself is not held up: it has its own interrupt.

A port has a second place where notes wait: its own MIDI queue, read by its app once per loop. A note that fm1-dock
hands over in 2 ms can lie there for 200 ms more.

## The checklist

**MIDI in**

- [ ] Set `HB_F_DRAW_MIDI` only after verifying its promise. `midi()`, `note()` and `cc()` draw nothing, load and save nothing.
      They change a value and set a "redraw" flag.
- [ ] `draw()` clears a redraw flag *before* it draws, not after. Otherwise a CC that comes meanwhile never shows.
- [ ] Everything is taken at once, not only notes. One clock tick or CC left in a queue holds up every note behind it.
      That happened to CS-1 and FM-106: notes alone 2 ms, with a CC in the stream 231 ms.
- [ ] Notes never overtake a waiting message to hide this. A CC may set how the next note sounds.
- [ ] A port (`modules/lib/hb_fm1.h`) takes a message in its `midi()` while `hbf_now()`, with `hbf_took()`, by the same
      code its loop uses: the loop's reader as a function for one message (`midi_take` in
      `modules/cs1/cs1/cs1.c`, `split_midi` in `modules/fm106/take.py`).
- [ ] A queue that is emptied when the synth stops for a new patch drops its notes, never its pedal, bend or CCs. VARIA lost a
      pedal up there, and every later note hung.
- [ ] Every message reaches the reader that wants it: an app with a second reader (HYP-1's remote mode) gets its messages in the queue
  while that one is on, not at once.
- [ ] A queue read in `render()` (the audio interrupt) is filled with `hbf_midi_isr`, not `hbf_midi`.
- [ ] An app's own ring that can be full: what finds no room is tried again from `draw()`, keys let go included (FLAT-20).
- [ ] The synth's own events (a patch, a knob) leave room in the queue for notes, and one that finds no room is sent again
      later. FM6 and PROPHET waited for a patch that was never queued, and no later one came through.
- [ ] The pedal up also takes its notes out of an arpeggio. FM-106's played them for ever.
- [ ] A list of held notes that is emptied ends their voices too. S1VAVE forgot the notes under the pedal, and they hung.
- [ ] Notes, pedal, CCs, knobs and pages for a few seconds, everything released: silence follows. Try several random runs.
- [ ] The short way, for an app whose reader draws, loads and saves nothing: `hbf_play(st, d1, d2, midi_in)` in the
      module's `midi()`, `note()` and `cc()`. It queues the message and runs the app's own reader at once.
- [ ] What cannot be taken during a draw is rare and written down in the module: it waits, and all behind it.
- [ ] The SMK-37's pads come as MIDI too, and may do what a button does: load a scene, change the section. Those wait for
      the end of `draw()` in a short list, in order, and the plain notes go past them (ORRERY, GLIMT: `midi_waits()`). The off of
      a key waits if its on does, and so does "all notes off". A full list ends in "all notes off", never in a lost off.
- [ ] `midi()` draws nothing in any state, the first seconds too: ROBOTIQUE's first message ended its intro, and drew the page
      from there. It sets a flag now, and `draw()` does the rest.
- [ ] A module with little RAM left: `hb_fm1.h`'s queue is 128 messages, and FM-1 SID no longer fitted. What is played at once
      needs no long queue: `cflags = -DHBF_MQ=32u`.
- [ ] A mode that writes what is played (step entry, a recording, an editor: ORRERY's STUDIO) takes its notes after the draw: they
      change what the draw is showing.
- [ ] `HB_F_MIDI_RT` (clock and transport from the audio interrupt) only when that handler is safe there. A Start can then
      pass a note sent just before it: tried in both orders, with the sequencer running and stopped. Never a second
      writer to a queue made for one: an interrupt in the middle of a write can lose a note-off.
- [ ] A port keeps what makes its author's version quick. FLAT-20 0.8 plays every note from a queue with its arrival
      time, read by the audio interrupt: fm1-dock fills that queue, and nothing on the screen can hold a note up.
- [ ] A port that could read notes while drawing in its own firmware (`LCD_IDLE`, `app_idle`, `idle_ok`) still does.
      OBERVAVE, S1VAVE, FLAT20, ARTIHIVE and BARK-EP lost that when we ported them.

**Drawing**

- [ ] Only what changed is drawn. A knob redraws its value, not the page.
- [ ] After every dialog (SAVE, a question) the drawing comes to rest. FMINI compared two marks made in different ways, and
      after a save to any slot but the first it drew its whole page for ever.
- [ ] A knob or a stream of CCs sets a flag, and the screen is drawn once for all of them, about 20 times a second.
- [ ] No calculation longer than 4 ms without a drawing call in between: MIDI is taken only while the host waits for the
      screen. S1VAVE's picture takes 12 ms, DUB-1's 39, MONK's face 61. Work it out in parts, a strip at a time, or call
      `hbf_breathe()` (`H->breathe`, fm1-dock 1.3) in its loops: once a row, or by a counter in the pixel and rectangle
      functions when there are many loops (`CV_BREATHE` in `modules/dub/take.py`).
      Work outside the drawing counts as well: FM-1 SID's play routine runs in the main loop, and breathes between two calls.
      But never `hbf_breathe()` in a function that starts the engine again or empties its queues: the note would be lost.
      Count text too: a font stored packed (`FONT_PACK`) is unpacked letter by letter, 23 ms for one page of HYP-1.
- [ ] What the screen shows is remembered ("drawn" marks, a signature) from *before* the drawing, for each strip. VOCODER
      and SCINTILLA set the mark afterwards; FIMBA drew two strips and kept the second one's values for both.
- [ ] What fm1-dock itself draws counts too: its top line took 6 ms twice a second, and MIDI waited for it.
- [ ] No flash write (a preset, a setting) while notes sound. Everything stops for it.

**Sound**

- [ ] With all voices, effects and the arpeggio on, the CPU in the top line stays under about 80 %, on one core too (some
      FM-1s have only one). Every effect tried: FM-106's TAPE alone went over 100 %, and the host stopped the synth.
- [ ] Float maths uses the chip's FPU: `cflags = -mcpu=r3 -mfprev1 -ffp-contract=off` in `module.cfg`. Without it each
      operation is a call (`__mulsf3`, `__addsf3`), and the build warns. That was FM-106's TAPE: 60 % of a block, now 6 %.
- [ ] Nothing in `render()` waits for the main loop.

**A new version of a port**

- [ ] The fix is in the synth's own repository too, or its next release is late again. What is not there yet is in
      `modules/patches/` or in `take.py`.
- [ ] All of our changes are in its `take.py`, and running it on the author's source gives the very files in the repo.
      Otherwise the next update loses them.
- [ ] What players saved survives. Save a changed preset, a setting and the chosen program with the old version, put the
      new one in, and look. FLAT-20 0.8 had a new bank format and a longer settings record: without a conversion every
      saved program was gone, and so was the chosen one.

## Measure it

In fm1-emu, with the very `.dock` that will be shared. One or two minutes for a synth:

```sh
./build.sh --midi-lat --only --modules none          # the test build (never for a real unit)
python3 tests/midi_late_test.py build/modules/mysynth.dock
python3 tests/midi_late_test.py --record docs/modules/mysynth.dock    # kept in tests/golden/midi_late.json
```

It plays notes from all three inputs, with clock and with a moving CC, while knobs turn and pages change, and follows
each note until the synth takes it. The limit is 8 ms. A port with an adapter trace must pass both queue checks. The audio comparison also runs
for traced ports. It compares onset spread with and without clock and CC traffic. It cannot prove absolute latency
or parity with the original. Fewer than 9 of 12 onsets in any phase makes audio inconclusive. For a synth where
notes edit a pattern, document an engine-state test before accepting an inconclusive audio result.

- [ ] On time with notes, clock, CCs and all of it at once.
- [ ] Not worse than the synth's own firmware, if it was one.
- [ ] After fast CCs during a redraw, the screen shows the last value.
- [ ] After a wild minute with the pedal, clock and page changes, no note hangs.
- [ ] Tried on a real FM-1 or SMK-37, over USB, MIDI IN and Bluetooth: the emulator has no radio.

A pull request that adds or changes a synth fails until its file has been measured. A late one can be accepted with a
reason (`--accept "why"`), up to 30 ms: no reason excuses more. That holds for that one file: the next version is measured again.

## Before merging or tagging

Run these checks from the repository root. Pull requests and release tags run them without an emulator.

```sh
python3 tests/midi_in_test.py --native
python3 tests/midi_late_test.py --selftest
python3 tests/midi_late_test.py --check
```

A green catalog check can include known exceptions. Read the counts. It checks recorded binaries in
`docs/modules`, and does not rebuild changed source or play fresh audio. When changing a port, build and measure
the candidate before copying it into the catalog. For host, input or shared adapter changes, rebuild all affected
modules and the timing firmware together, run `python3 tests/midi_in_test.py` in the emulator and remeasure the
affected artifacts. Include a clock-plus-moving-CC run and confirm the last controller value after redraw.
Keep the candidate hashes, queue waits, onset coverage and exceptions with the review. Do not copy a previous
waiver to a changed binary. State the reason, affected mode and retest condition for each exception.

For release packages compare the modules actually bundled with the tested binaries. Check both boards, including
FX and PLAY under load, sustain, repeated notes, Note On velocity zero, bank/program changes, switch and retrigger
after overflow. Verify held state after release as well as silence. USB channel 16 simulates only the host BLE
entry point. Test real radio delivery and disconnect separately. Never install a timing build on hardware.
