# Input plan: one note path, and a clean contract for synths

Status: proposal, 2026-11-29, for review before any code. Branch `bigscreen` (on `ble-central`) has a first
TRANSPOSE that works only for synths the host plays itself; this plan replaces how it is wired, not what it does.

## 1. Goals

1. **Easy porting.** A synth from another firmware (Dinghy apps, fm1-base, M-VAVE's own, Optimist, Vector37) moves
   into the dock with as little of its code changed as possible, and less to write than today.
2. **Clean interfaces for input features.** TRANSPOSE, MIDI mapping (CC remaps, channel routing, splits), scale
   lock, chord, arpeggiator, a sequencer's recording: each is one piece in one place, works the same for every
   synth and every source, and can come from the host or from an add-on.
3. **Nothing breaks on the way.** Every existing synth plays exactly as before until it is moved over, and a moved
   synth plays exactly as before with the features off (tested, not assumed).

## 2. What there is today (dock.c, 1.1 branch)

Where notes and controls come from, and what happens to them, all in `app_main` and helpers:

| Source | Code | To the synth | Out over MIDI |
|---|---|---|---|
| FM-1 keys, not sensed | `held[k] = base + k` | `play_note` -> `note()` (or `ui(KEY)` for a panel synth) | `midi_send`, MIDI CH's channel |
| sensed keys (velocity, pressure) | `sense_take`, `sheld`, `press_sent` | the same, + poly pressure via `at_route` | the same, + poly AT |
| SMK-37 outer keys | `smk_extras`, `smk_outer[]` | `smk_send_ch` -> `midi()` / `note()` | yes, own channel logic |
| SMK-37 pads | `smk_pad_hit`, chords mode | channel 10 / chord notes | yes |
| SMK-37 wheels, faders | `smk_pitch`, CC 70..73, CC 1 | `midi()` / `cc()` | yes |
| KNOB1..4 with KNOBS CC | `knobs_cc` | as MIDI in (LOCAL) | yes |
| MASTER knob with MASTER CC7 | `master_cc7` | no | CC 7 |
| USB, BLE (one ring), DIN | `midi_get`, `din_get` | `midi()` or `note()`/`cc()`; MIDI CH filters; CC7 VOLUME eats CC 7; AFTERTOUCH reroutes | DIN with THRU |
| clock, transport | `rt_in` (TIMER5) -> audio ISR or `rt_late` | `midi()` with HB_F_MIDI_RT | no |
| a panel synth's own keys | inside the synth | inside the synth | the synth sends them (`h->midi_send`); SMK-37 learns their channel (`mod_ch_learn`) |

Problems this shows:

- **No single place.** MIDI CH, LOCAL, THRU, CC7, AFTERTOUCH and TRANSPOSE are each tested by hand in several
  branches; every new feature means finding all of them again (TRANSPOSE already missed the panel synths).
- **Panel synths bypass the host for pitch.** 21 of 28 synths (and VARIA) get keys as positions and make notes and
  their MIDI out themselves, each its own way. Nothing the host adds reaches them.
- **Held-note bookkeeping is scattered.** `held[]`, `sheld`, `smk_outer[]`, the pads' own, `at_poly[]`: each knows
  how to end what it started, for its own source only. A feature that changes a note (transpose) or makes several
  (chord) needs that bookkeeping in one place.
- **Settings are bits in `st.spare[1]`** (now to bit 23); input features need more room and a version.

## 3. The design in one picture

```
 sources                       the input path (host, main loop)                         sinks
 ─────────                     ─────────────────────────────────────────────            ─────
 FM-1 keys ─┐                  ┌───────────┐ ┌────────┐ ┌──────────┐ ┌──────────┐ ┌─────┐   ┌─> the synth
 sensed  ───┤  normalise to    │  FILTER   │ │  MAP   │ │ TRANSPOSE│ │ add-on   │ │HELD │───┤   (note/midi)
 SMK keys ──┼─> an event ─────>│ MIDI CH,  │>│ CC, AT,│>│  (keys / │>│ stages:  │>│ map │   ├─> MIDI out
 pads ──────┤  {src, st, d1,   │ LOCAL     │ │ splits │ │   all)   │ │ scale,   │ │     │   │   (USB DIN BLE)
 wheels ────┤   d2, vel, key}  └───────────┘ └────────┘ └──────────┘ │ chord,   │ └─────┘   └─> taps (BIG
 knobs ─────┤                                                        │ arp ...  │               SCREEN, seq)
 USB BLE DIN┘                                                        └──────────┘
 clock ──────────────────────────── (time-critical: its own path, as now; stages may listen) ──────────────>
```

### 3.1 The event

One struct for everything that goes in, whatever its source:

```c
typedef struct {
    uint8_t src;      /* HB_SRC_KEYS, _OUTER, _PADS, _WHEELS, _KNOBS, _USB, _BLE, _DIN, _SEQ (an add-on's own) */
    uint8_t st;       /* MIDI status with channel (0x90 | ch ...) */
    uint8_t d1, d2;   /* note / CC number, velocity / value */
    uint8_t key;      /* the physical key or pad that made it (0xFF: none): for LEDs, and to end what it started */
} hb_ev_t;
```

Keys become note on/off with the key's velocity; pressure becomes poly AT; wheels pitch bend and CC 1; faders,
knobs their CCs. From here on nothing cares where an event came from except a stage that asks (`src`).

### 3.2 The stages, in a fixed order

1. **FILTER**: MIDI CH (external sources only), LOCAL (local sources go out only).
2. **MAP**: CC7 VOLUME, AFTERTOUCH routing (today's `at_route`), KNOBS CC; later the MIDI mapping tables (CC to
   CC, channel routing, key splits and layers). One table-driven stage, its tables in a settings record (3.5).
3. **TRANSPOSE**: semitones, on the sources its setting names (KEYS: the unit's own keys, outer keys, its MIDI out;
   ALL: MIDI in too). Pads and channel 10 never (drums).
4. **Add-on stages**, in a fixed order by kind: scale lock, chord, arpeggiator. A stage may pass an event, change
   it, drop it, or emit more (a chord). Bounded: no blocking, at most N events out per event in.
5. **HELD MAP** (always last): for each note on that left the path, what it became (note(s), channel, sink), keyed
   by where it started (`src`, `key` or input note). The note off follows the map, not the stages: a setting that
   changes while a key is held never strands a note. This replaces `held[]`, `smk_outer[]`, the pads' and
   `at_poly`'s bookkeeping, and gives "all notes off" for LOCAL / CH / module changes in one call.

### 3.3 The sinks

- **The synth**: `midi()` if it has one, else `note()` / `cc()`, as today.
- **MIDI out**: the unit's own events (keys, pads, wheels, knobs) after the stages, on MIDI CH's channel; THRU for
  DIN as today. One place decides what goes out, so a transposed SMK-37 plays a transposed FM-1.
- **Taps** (read-only): BIG SCREEN needs none; a sequencer add-on records from here.

### 3.4 Clock and transport

Stay on their own time-critical path (TIMER5 -> audio ISR, `rt_in`), as now: the path above runs in the main loop
and must not delay them. Stages that need time (arpeggiator, sequencer) get clock as a read-only listener.

### 3.5 Settings

A versioned settings record for the input path (`rec_save` key "HBIN"), not more `st.spare` bits: TRANSPOSE and
its source set, the MAP tables, the add-on stages' order and on/off. TRANSPOSE moves out of `st.spare[1]` before
1.1 ships (it was never released there). The page can read and write the record (dock protocol), so MIDI
mapping can be edited in the browser rather than on the 240 x 240 screen.

## 4. The synth's side: three ways to take input

The survey (section 7) settles how a synth should join the path. Two facts decide it:

- **Most panel synths filter MIDI in by a channel of their own** (CS-1, FM-106, GATOR, VECTOR37, ATEK303,
  OBERVAVE, ARTIHIVE, FIMBA). If the host pushed their keys' notes in as MIDI, a synth set to channel 3 would drop
  its own keys. And their mono stacks, step entry, local gates and LEDs hang on their key code, not on MIDI in.
- **About 15 of them turn a key into a note with the same expression**, `53 + 12*oct + k` (their own octave
  variable), and most keep the note they started (`held[k]`) for the note off.

So the host does not take their keys away. It is asked, at the one place a key becomes a note:

| Mode | For | Keys | What the synth changes |
|---|---|---|---|
| **NOTES** | synths the host plays (EMINENT, ENSEMBLE, KEYS, FM6, PROPHET, FMINI-1, SINE) | the host plays them through the path | nothing |
| **ASK** (new) | panel synths whose keys play pitches (class a, and b in its play layer) | the synth's own code, as now | one expression: `note = H->key_note(53 + 12*oct + k, k)` |
| **RAW** | keys that are not pitches (AMB-1, DUB-1, FOMNI, NIAGARA, MINIPOPS) | the synth's own | nothing; OPTIONS says NOT IN THIS SYNTH for pitch features |

```c
/* hb_host_t, new at its end (size-checked as every field): the note key k plays, given the one the synth would
 * play (its own octave applied). The host's path applies (TRANSPOSE, scale lock, a key split): the note to play,
 * or HB_NO_NOTE (a stage dropped it). While key k is held it returns what it returned when k went down, so a
 * synth that works the note out again at key up (ARP 2600, ATEK303) still ends the note it started. */
uint32_t (*key_note)(uint32_t note, uint32_t k);
static inline uint32_t hb_key_note(const hb_host_t *h, uint32_t note, uint32_t k)   /* (an older host: unchanged) */
{
    return HB_HOST_HAS(h, key_note) ? h->key_note(note, k) : note;
}
```

Why this and not the host pushing notes in:

- **One line per synth**, at code that already exists; every mono stack, layer, LED, local gate, MIDI-out channel
  and step entry stays exactly as the synth had it. Porting a new synth is "wrap your key-to-note expression".
- **No channel problem**: nothing goes through the synth's MIDI in.
- **No octave guessing**: the synth passes the note it would have played, so the host need not know its octave
  (`hb_key0` stays only for the SMK-37's outer keys; five synths lack it today, see 7).
- **Older hosts**: `hb_key_note` returns the note unchanged; a synth built for 1.1 still runs on 1.0.
- **Stable note offs**: the host remembers per held key what it gave, so changing TRANSPOSE (or a scale) while a
  key is held never strands a note, even in synths that recompute at key up.
- The synth sends its own MIDI out as before, now with the note the host gave: a transposed SMK-37 sends
  transposed notes, and the SMK-37's `mod_ch_learn` keeps working (it compares with `key_note`'s answer).

What ASK cannot do: turn one key into several notes (a chord, an arpeggio). Those stay for NOTES synths and MIDI
in, through the path; most panel synths have their own arpeggiators anyway. If a panel synth later wants them, a
**PUSH** mode (the host plays its keys into a channel-free entry, `key_play()`) can be added then, for that synth,
without changing ASK.

Velocity and pressure stay the synth's, as now (the survey: CS-1 and MONK-1 measure their own).

### 4.1 Porting, then

1. Wrap the key-to-note expression: `note = hb_key_note(H, KEY0 + 12 * oct + k, k);` (and at key up, if the synth
   works it out again there, the same call: the host answers with what it gave at key down).
2. Call `hb_key0(H, ...)` from `draw()` if the synth has its own octave (for the SMK-37's outer keys), as now.
3. Nothing else. `docs/develop.html` gets a "Keys and notes" section: NOTES, ASK, RAW, with this recipe.

## 5. Add-on stages (the service kind)

The service add-on kind (planned with BIG SCREEN) gets one more tap: **a stage** in the input path.

```c
/* an add-on's stage: called for each event in order; emit() puts an event on (to the next stage); return 1 if it
 * took the event (dropped, or replaced by what it emitted), 0 to pass it on unchanged */
int (*stage)(const hb_ev_t *ev, void (*emit)(const hb_ev_t *e));
uint8_t stage_order;   /* HB_STAGE_SCALE, _CHORD, _ARP: where it sits among add-on stages */
```

Scale lock, chord, an arpeggiator, a sequencer's recording are then add-ons with no firmware change each. One-to-one
stages (transpose, scale lock, a key split) reach every NOTES and ASK synth and all MIDI in; one-to-many stages
(chord, arpeggio) reach NOTES synths and MIDI in (a panel synth would need PUSH, section 4).

## 6. Order of work (each step ships on its own)

1. **Golden traces first** (tests only). For every synth: a scripted key session (keys, sensed velocities, OCT,
   pressure; on the SMK-37 build outer keys, pads, wheels) recorded in the emulator as (a) the audio and (b) the
   MIDI out. Kept as reference. Every later step must reproduce them exactly with the new features at their
   defaults.
2. **The path in the host, behaviour unchanged.** The event, FILTER / MAP / TRANSPOSE / HELD, the sinks, the "HBIN"
   record. Today's options re-expressed as stages. Pass: all golden traces identical, emu_test, smk_test, ble_test.
3. **The synth contract.** `key_note` / `hb_key_note`, the held-key memory. A synth says ASK by calling it (the
   host notes the first call; until then a panel synth counts as RAW and OPTIONS says NOT IN THIS SYNTH for pitch
   features). `develop.html` section.
4. **VARIA moved over**, then the other panel synths one by one (section 7), each passing its golden trace at
   TRANSPOSE 0 and a transposed one at +3 / -5. The class (c) synths stay RAW. Fix on the way the bugs the survey
   found (7.2).
5. **MIDI mapping** as MAP tables, edited on the page.
6. **The service kind's stage tap**, then scale lock as the first add-on stage.

## 7. The synths (survey, 2026-11-29)

### 7.1 By mode

| Synth | Flags | Mode | Where its key becomes a note | Its MIDI out | Notes |
|---|---|---|---|---|---|
| EMINENT, ENSEMBLE, KEYS | S / S / - | NOTES | host | host | omni |
| FM6, PROPHET | DATA | NOTES | host | host | mono stacks on MIDI in |
| FMINI-1 | - | NOTES | host (+ its patch octave, :737) | host | its MIDI in is not shifted |
| B3 ORGAN | S P | ASK | b3/b3.c:169 | none | MIDI in a separate mask |
| FLAT-20 | S P | ASK | flat20.c:1230 | ch 1 | no `hb_key0` |
| FM-106 | S P | ASK | fm106.c:2126 (SEQ page: entry) | its channel | local gate |
| CS-1 | S P | ASK | cs1.c:972; sensed keys cs1.c:998 | ch 1 | HOME + key: tones |
| SCINTILLA | S P X | ASK | scintilla.c:937 | ch 1 | `KEY_BASE` |
| MONK-1 | S P | ASK | app/ui.c:171 (+ its sensed path) | ch 1 | MIDI in skips its stack |
| GATOR | S P | ASK | app.c:771 | none | HOME + key: engine |
| ARP 2600 | S P | ASK | arp_module.c:279 | none | key up recomputes (bug) |
| SID | S P | ASK | fm1sid.c:735 | none | no `hb_key0` |
| VECTOR37 | S P | ASK | panel_fm1.c:304 | TRS only | EDIT: pads; no `hb_key0` |
| VARIA | P D X RT | ASK | varia_module.c:1374 | none | step editor keys |
| ATEK303 | S P RT | ASK (play layer) | app.c:1467 | its channel | keys: root / step / preset by layer |
| OBERVAVE, S1VAVE | S P | ASK (play layer) | :1734 / :1551 | track ch / ch 1 | layers: steps, mixes |
| ARTIHIVE | S P | ASK (poly mode) | artihive.c:501 | its channel | drone mode: voices; no `hb_key0` |
| FIMBA | S P | ASK (keyboard layout) | kalimba.c:108 (cents) | its channel | tine layout: scale degrees; no `hb_key0` |
| AMB-1, DUB-1 | S P | RAW | keys toggle pitch classes | generated, ch 1 | |
| FOMNI, NIAGARA | S P | RAW | strings, scenes | | |
| MINIPOPS | P | RAW | drum toggles | none | |

(S SCREEN, P PANEL, X XBTN, D DATA, RT MIDI_RT.) Mixed synths (ATEK303, OBERVAVE, S1VAVE, ARTIHIVE, FIMBA) ask only
where a key plays a pitch; in their other layers a key is UI and is not asked about.

### 7.2 Found on the way (fix when each is moved)

- ARP 2600 (`arp_module.c:289`), ATEK303 (`app.c:1467`), ARTIHIVE (its MIDI out's note off) work the note out
  again at key up from the current octave: an octave change while a key is held strands a note. `key_note`'s
  held-key memory fixes it for the host's part; their own octave part needs `held[k]`.
- `hb_key0` is missing in FLAT-20, SID, VECTOR37, ARTIHIVE, FIMBA: on the SMK-37 their outer keys do not follow
  the synth's octave.
- MONK-1: MIDI in bypasses its key stack (mono behaves differently from USB than from its keys).

## 8. Decisions (2026-11-29)

1. TRANSPOSE's default sources: KEYS (the unit's keys and what they send); ALL (MIDI in too) is an OPTIONS choice.
2. ASK is the panel synths' contract, with PUSH from the start (decided later the same day: the arpeggiator and the
   sequencer play every synth, section 10): each ASK synth also gives the host its play entry.
3. All synths move in the next release: it ships when every ASK synth passes its golden trace (at TRANSPOSE 0, and
   transposed at +3 / -5).
4. The bugs in 7.2 are fixed in the same step as each synth's move.

## 9. Status

- **Step 1 done (2026-11-29).** `tests/golden.py`: all 28 synths (VARIA via `--extra`), FM-1 and SMK-37, recorded
  from the pre-refactor images. Needs an fm1-live with `FM1_ADC_QUIET` (fm1-emu branch `adc-quiet`): with the pills'
  count of noise, what pressure did depended on the main loop's timing, and an unchanged host showed differences.
  Allowed and reported, not failures: MIDI out up to 2 ms later or sooner (sent from the main loop), and VECTOR37's
  audio (it sheds voices by its own measured render time: the flash cache, so the host's code layout, moves it).
- **Step 2 done, uncommitted.** `firmware/src/input.c` / `input.h`: the keys, the outer keys, pads, faders, wheels,
  KNOBS CC, MASTER CC7 and MIDI in through `in_put()`; HELD replaces `held[]` and `smk_outer[]`; TRANSPOSE in the
  "HBIN" record. Golden traces: 28 / 28 on both boards; emu_test all passed (32); smk_test all but `ble` (stale since
  BLE became an add-on: fails on the pre-refactor package too). The traces caught one bug on the way (the SMK-37's
  C6 let go as note 0: the outer keys are keybed numbers 0..4, 32..36).
- One change in behaviour, on purpose: a key let go by an OPTIONS change (LOCAL, MIDI CH) no longer sends a second
  note off when it is lifted.
- Steps 1 and 2 committed (branch `bigscreen`: BIG SCREEN, TRANSPOSE, the golden traces with this plan, the input
  path, four commits); fm1-emu `adc-quiet` is PR #248.
- Next: step 3, the `key_note` contract with the play entry (section 10).

## 10. PLAY: arpeggiator, sequencer, scale lock (decided 2026-11-29)

The user's choices: the arpeggiator and a simple sequencer play **every synth** (not only those the host plays), and
they live in **one add-on**, PLAY, with scale lock, behind **one new add-on kind for input stages** (chord, other
MIDI effects later: no new kind each). Whoever does not add PLAY keeps the room.

### 10.1 What a synth does (step 3 grows by one line)

```c
/* hb_host_t, at its end (a synth checks size first: the inline helpers below do) */
uint32_t (*key_note)(uint32_t note, uint32_t k, uint32_t vel);  /* ASK: key k goes down (vel > 0) or up (0); the note
                                                 * to play, or HB_NO_NOTE: the host took the key (an arpeggio's) */
void (*play_entry)(void (*play)(uint32_t note, uint32_t vel));  /* PUSH: the synth's own "a key plays this note" */
```

- `hb_key_note(H, note, k, vel)` wraps the key-to-note expression, at key down and at key up. At key up the host
  answers with what it gave at key down (the held-key memory), whatever changed since.
- `hb_play_entry(H, fn)` in `init()`: `fn(note, vel)` does what the synth's key down (vel > 0) or key up (0) does
  after it has its note: its voice or mono stack, its LEDs if it wants, its own MIDI out on its own channel. The
  host calls it from the main loop only (as `ui()`), never from the audio interrupt. A synth without it is ASK
  only: TRANSPOSE and scale lock reach it, the arpeggio and the sequencer do not (PLAY says NOT IN THIS SYNTH).
- NOTES synths need neither: the host plays them. RAW synths call neither.

### 10.2 The stage kind

An `hb_file_t` flagged `HB_F_STAGE` (tools/hbmod.py `kind = stage`, modules/stage.ld), at most one in the dock (1.x:
PLAY is the only one). It runs in place from flash in the main loop, with RAM of its own: `HB_ST_RAM`, 1 KiB below
BIG SCREEN's (the host's RAM shrinks to 61 KiB; the SMK-37 host's .bss ends 12 KiB short of it). Descriptor
`hb_stage_t` (firmware/dock/hb_stage.h):

```c
typedef struct {
    uint32_t magic, abi;
    const char *name;
    uint32_t n_params; const hb_fx_param_t *params;    /* its page, drawn by the host as EFFECT's is */
    const char *(*label)(uint32_t k);                   /* (as an effect's: optional) */
    void (*show)(uint32_t k, int32_t v, char *out);
    int  (*init)(const hb_stage_host_t *h);
    void (*set)(uint32_t k, int32_t v);                 /* value k (the host keeps them, as EFFECT's) */
    int32_t (*key)(uint32_t note, uint32_t vel, uint32_t src);   /* a note of the unit's own goes down / up: the
                                                         * note to play (scale lock), or -1: taken (the arpeggio's) */
    void (*tick)(uint32_t ms);                          /* the main loop, every pass */
    void (*clock)(uint32_t st);                         /* MIDI clock and transport (F8 FA FB FC), from the main loop */
    void (*stop)(void);                                 /* end every note it plays (the synth changes, LOCAL, ...) */
} hb_stage_t;
typedef struct {
    void (*play)(uint32_t note, uint32_t vel);          /* to the synth (note(), or its play entry) and MIDI out */
    uint32_t (*ms)(void);
    int  (*load)(void *p, uint32_t n); void (*save)(const void *p, uint32_t n);   /* its record (the pattern) */
    uint32_t (*can_play)(void);                         /* 0: the synth takes no notes from the host (RAW) */
} hb_stage_host_t;
```

Where it sits: after TRANSPOSE, before HELD, for the unit's own notes (the keys, the SMK-37's outer keys, an ASK
synth's keys). MIDI in does not go through it in 1.x (a DAW has its own). Pads and channel 10 never.

### 10.3 PLAY's page (OPTIONS, PLAY; the host draws it, as EFFECT's)

| Line | Values |
|---|---|
| ARP | OFF, UP, DOWN, UP-DOWN, ORDER (as played), RANDOM |
| RATE | 1/4, 1/8, 1/8T, 1/16, 1/16T, 1/32 |
| OCTAVES | 1..4 |
| GATE | 10..100 % |
| LATCH | OFF, ON (the notes keep going when the keys let go; a new chord replaces them) |
| SEQ | OFF, REC, PLAY |
| STEPS | 0..32 (what is recorded; turned down: steps cut from the end; 0 clears) |
| SEQ RATE | as RATE |
| SEQ KEYS | PLAY (the keys play over it), TRANSPOSE (a key moves it, from its first note) |
| SCALE | OFF, MAJOR, MINOR, DORIAN, MIXOLYD, PENTA, MIN PENTA, BLUES, HARM MIN |
| ROOT | C .. B |
| TEMPO | 40..240 BPM; MIDI clock in, while it runs, sets it instead (the line says MIDI) |

- **REC**: each key press is a step (keys pressed together, up to 4: one step); SEL on the SEQ line adds a rest.
  The pattern is the add-on's record (32 steps x 4 notes + its length: 132 bytes), kept over power-off.
- **PLAY** loops from step 1 at SEQ RATE; MIDI start (FA) restarts it, stop (FC) stops it while clock is in use.
- Order: SCALE first (a key's note is snapped down to the scale), then the arpeggio, the sequencer's recording
  after both. The sequencer's notes go straight to the synth (not arpeggiated in 1.x).

### 10.4 Timing

The stage runs in the main loop (a synth's play entry and `ui()` must never meet). The loop goes round between
screen frames, so an arpeggio's steps can come a few ms late; measured in the emulator from MIDI out's timestamps
before release, and if it is too much the stage gets a tick from TIMER5 that only sets "a step is due" (the
playing stays in the main loop). Clock in: `rt_in` counts F8 and keeps FA / FB / FC for the main loop.

### 10.5 Order of work (replaces steps 3 to 6 of section 6)

3. `key_note` + `play_entry` in the host, the held-key memory, NOT IN THIS SYNTH; rename `in_put` -> `in_route`.
4. The stage kind and PLAY (arp, sequencer, scale lock), first for the synths the host plays (SINE...): tested in
   the emulator with scripted keys and MIDI out timestamps.
5. VARIA moved to ASK + PUSH, then every other ASK synth (7.1), each passing its golden trace at 0, +3, -5, and an
   arpeggio check. 7.2's bugs fixed on the way.
6. MIDI mapping (MAP tables, the page).

## 11. Channels: several synths at once (packs, 2026-12-01)

A synth of parts plays several synths at once, each on its own MIDI channel; the host still runs one module.

- **A pack is a config file.** `modules/band/module.cfg` says `parts = ensemble:1 arp2600:2 minipops:10 fxbox:11`;
  tools/hbmod.py builds each part from its own directory with its own module.cfg's flags, the file with its
  descriptor under its own name (`-DHB_PART=pack_arp2600`, hb_module.h), and the module itself is
  `modules/lib/pack.c` with the list (`pack_parts.h`, in the build directory). A part with code in RAM, float flags
  (FM6) builds the same. The pack routes notes, CCs and MIDI in by channel, renders every part into the block, and is
  the host to its parts: the part in front draws and gets the knobs and buttons (the knobs' CCs too: the host sends
  them on `key_ch`'s channel), the others get a host whose drawing, LEDs, settings and banks do nothing. SEL (the
  SMK-37's SCALE) puts the next part in front; after the last comes the tracker's page. The SMK-37's pads (channel 10)
  play the part on 10.
- **Notes reach a part in the audio interrupt.** note(), cc() and MIDI in queue what they get (256 deep); render()
  hands it to the parts before they render, where the tracker's notes are given too. A note given from the main loop
  only sounds at the next render anyway, so this costs no time, and a part never gets a note in the middle of
  another (the main loop's in its note() while the interrupt gives it the tracker's).
- **The keys' channel** (`hb_host_t.key_ch`): the module says which channel the unit's keys play it on; HELD keeps
  each key's (a key let go ends where it began), and MIDI out follows it when MIDI CH is ALL. 0 for every other synth:
  nothing changes for them.
- **PLAY across parts** (stage ABI 3: `hb_stage_host_t.ch`, `play_ch`): the arpeggio belongs to the part it was
  switched on in (it takes that part's keys and plays there; the other parts' keys play as they are). The steps are
  kept in lanes, one a channel (up to 4, 48 steps among them, chords of 4): a part's keys record into its lane, all the
  lanes play at once, each over its own length (3 against 4 goes round in 12), and STEPS, a rest and TRANSPOSE are the
  front part's lane's. Any other synth has one lane of up to 48 steps (it was 32). The record is PLP3, 232 bytes.
- **The tracker** (pack.c, the page after the parts): a track for each of the first four parts, 16 patterns of up to 16
  rows, a song of up to 128 patterns (PKS2, 7448 bytes; a PKS1 song is converted at load; it may carry 24 lines of
  words that the pack hands to one part's data() at its start: VOCODER's song words), a cell a note or chord of 3, OFF, its velocity and a CC (FX). It plays in the
  audio interrupt on a 32-frame grid (0.7 ms: a row's hits land 22048 samples apart where 22050 is exact); MIDI clock
  (HB_F_MIDI_RT: in the audio interrupt) paces it at 6 clocks a row while it comes, start and stop too. Its notes go
  out over MIDI from the main loop, up to a block (5.8 ms) after they sound. The song is the pack's bank (SAVE).
  Controls: the comment at the top of pack.c. It is a library now (modules/lib/tracker.c, docs/TRACKER.md): a module
  can host it with its own number of tracks, patterns and FX slots.
- **Timing under the screen**: a full screen takes a few hundred ms to draw, and the stage ran only between draws.
  The host now runs the stage's tick while the main loop waits for a screen transfer (`lcd_yield`, once a ms, never
  from within the input path or the stage).
- **Room**: the SMK-37's host image is 140 bytes from its limit (the slot table at 0x02014000); boot, OPTIONS pages
  and ABOUT are compiled for size (`COLD`). The CC from PLAY's steps (a `play_cc`) was left out for it: the tracker
  gives its CCs to the parts itself.

Found on the way:
- ARP 2600's sequencer page wrote the step line past its 24 bytes (`p += 3` after a two-letter note name: on into
  whatever the stack held), over the saved registers: a crash or not by what ran before it. Fixed; it is in the
  module on its own too.
- The tests on the SMK-37: fm1-live numbers its encoders by knob (K1 0 .. K8 7: SELECT e1, ALGORITHM e2, PRESETS e3,
  not the FM-1's e0, e1, e6), and the SMK-37's decoder (the stock one's) misses the first detent of a turn from rest
  or the other way. `Play.turn` turns one more there. PLAY's page tests pass on the SMK-37 now (they never did).
- The SMK-37's main loop can be 100 ms and more in a screen's drawing; a button pressed in the same pass as HOME is
  handled before HOME opened the list, so HOME + a button wants the button a moment after HOME (the tests: 300 ms).

- **FXBOX** (modules/fxbox, 2026-12-02): ORRERY's effects box (orrery-fm1 `instruments/electronic_fx.c` and the
  headers it takes, copied unchanged into `modules/fxbox/md/`) behind a module wrapper, `fxbox.c`, played as ORRERY's
  PARTS page plays it: from F3, the white keys are its eight gestures (RISE, FALL, ARC, SPARKLE, DROPS UP, DROPS DOWN,
  METAL FALL, BUBBLE RISE: hits through the minor pentatonic two octaves up from the key, orrery.c's runs), the first
  F# the wind's gust while held, the other black keys its thirteen sounds one hit each; notes outside those three
  octaves the ALGORITHM sound at their pitch. SELECT the gestures' speed. The gestures step in FXBOX's render, to the
  sample (ORRERY steps them in its main loop; a pack runs only the front part's), so they play from the tracker with
  the tracker in front; notes, CCs and knobs reach the instrument through two queues the render takes (each with one
  writer: notes and CCs come from the audio interrupt in a pack, the knobs from the main loop). On its own (10 KB,
  its render 4 KB in RAM) and BAND's fourth part on channel 11: the tracker's fourth track. The first part not
  written for fm1-dock: what a part needs is a descriptor, nothing of the pack's.
- **The tracker is the parts' clock** (2026-12-02): on its own tempo it counts in MIDI clocks, six a row, and gives
  each clock (F8) to the parts with HB_F_MIDI_RT, start (FA) with PLAY and stop (FC) with its stop; by MIDI clock the
  parts have the clock's, as before. A part's own sequencer then runs with the tracker.
- **Program change in the tracker** (2026-12-02): a cell's FX is no CC, CC 1..127, or PC (KNOB3 left from none),
  KNOB4 the CC's value or the program. A row gives its CC or PC to the part before its notes, so the notes play the
  new sound (or, for the VOCODER's CC 75, the new phrase). tests/golden.py reads USB MIDI out by each message's
  length (a program change is two bytes; clock and transport stay out, as the references have them).
- **KLINGKLANG**: fm1-klingklang's MINIMOOG 1, VOCODER 2, POLYMOOG 3 and ROBODRUMS 10 as a pack. The pack lives in
  fm1-klingklang (`modules/klingklang/module.cfg`, `parts = ../minimoog:1 ../vocoder:2 ../polymoog:3 ../robodrums:10`:
  a part's directory relative to the pack's), built with this repo's hbmod and pack.c; from fm1-klingklang 9051a2d
  their sequencers follow MIDI clock. 58 KB of code, 12 KB of RAM; all four playing, the worst block is 60 % of its
  time in fm1-emu (57-58 % on the SMK-37 itself; BAND 13 %), none of its code in RAM. Played by the tracker at 120
  and 90 BPM, ROBODRUMS' and MINIMOOG's steps fall on its sixteenths within 1 ms (SMK-37 2 ms); stopped, silent.
  Their sum can reach full scale: a pack has no levels yet.
- With four parts, SEL to the tracker is four presses; on the SMK-37 they want 400 ms each (a part's full screen is
  slow to draw there), as in the tests.

Tests: tests/band_test.py (parts, the arpeggio and the lanes across parts, the tracker: rows and channels, its time in
the sound, MIDI clock; FXBOX: a gesture, a hit, the gust, a note by MIDI; its track's time; a gesture from the tracker) and tests/play_test.py pass on both boards, the FM-1 also with `FM1_LCD_TIMED=1`.

- **MIX** (2026-12-02): a page after the tracker; KNOB1..4 the parts' levels (0..100 %, a square law; SELECT the next
  four), the pack's own settings, apart from the song. A part at 100 % renders straight into the block as before; below,
  into a buffer first and in at its gain; at 0 % it still renders (its own sequencer keeps time) and is not heard.

Not yet: a part's own settings and presets (each starts from its defaults), more packs.
