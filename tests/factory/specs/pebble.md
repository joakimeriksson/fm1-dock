<!-- factory:spec -->
## Draft spec: PEBBLE
A small monophonic synth for bass and leads, original (after no particular instrument): one oscillator (saw or
square with pulse width), a sub-oscillator an octave down, a resonant 2-pole low-pass with its own envelope, an
ADSR amplifier, glide. The factory's trial spec (tests/factory/specs/pebble.md): small enough to build in one run,
every target measurable.

```toml
[module]
name = "PEBBLE"
dir = "pebble"
kind = "module"
base = "eminent"

[reference]
what = "an original monosynth: no reference instrument"
source = "none"
licence = "n/a"

[budgets]
cpu_worst_pct = 15
ram_kib = 8
flash_kib = 16
polyphony = 1

[[targets]]
what = "tuning, MIDI 69 with the filter open"
value = "440 Hz"
tolerance = "+-3 cents"
source = "equal temperament, A4 = 440 Hz"

[[targets]]
what = "note priority"
value = "last note; releasing it returns to the previous held note (legato, no retrigger)"
tolerance = "exact"
source = "spec"

[[targets]]
what = "glide time, KNOB4 at its default"
value = "0 ms (off); up to 1 s at the top"
tolerance = "+-10 %"
source = "spec"

[[targets]]
what = "level, one note at velocity 127, filter open"
value = "-12 dBFS peak"
tolerance = "+-3 dB"
source = "spec: leaves headroom for the host's effects"

[[pieces]]
what = "a bass line C2-C3, staccato, then legato with glide"
shows = "a clean, stable pitch; glide only on legato; no clicks at note on or off"

[[pieces]]
what = "a held C3 with the filter swept from closed to open, resonance at maximum"
shows = "a smooth sweep, resonance that sings but does not blow up or go silent"
```

**Panel:** KNOB1 cutoff, KNOB2 resonance, KNOB3 filter envelope amount, KNOB4 glide; ALGORITHM picks the wave
(saw, square, square + sub). Velocity scales the level and the filter envelope.

**Rights:** original code, GPL-3.0-only. No reference to copy from.
**Open questions for the maintainer:** none (trial).
**Notes:** none.
