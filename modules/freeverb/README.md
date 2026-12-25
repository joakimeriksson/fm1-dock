# FREEVERB

Freeverb as an fm1-dock effect, by [Jeremy-MW](https://github.com/Jeremy-MW): a reverb under whatever synth plays,
picked in OPTIONS > EFFECT. From his own repository,
[Jeremy-MW/freeverb-fm1-dock](https://github.com/Jeremy-MW/freeverb-fm1-dock) at c9d272f, GPL-3.0-only (issue
[#160](https://github.com/joakimeriksson/fm1-dock/issues/160)). The algorithm is Jezar's public-domain Freeverb; the
code is new, integer only.

| Knob  | Range  | Does |
|-------|--------|------|
| ROOM  | 0-100, then FREEZE | Decay (feedback 0.70-0.98). Past 100 the input shuts and the tail is held for ever |
| DAMP  | 0-100 % | How fast the highs die in the tail |
| WIDTH | 0-100 % | 0 is mono, 100 is full stereo |
| MIX   | 0-100 % | Dry/wet. 0 returns the input bit for bit |

It runs at 22.05 kHz (a 5-tap low-pass and decimation in, linear interpolation out) with 7 combs and 4 allpasses a
channel, the original's delay times, so its 16-bit lines fit in the effect's 24 KiB: 1516 B of code, 22768 B of the
effect RAM, one 4 KiB sector of the add-on room. About 9 % of a block.

## What is changed here (take.py)

`take.py` copies `freeverb.c`, its host tests (`test/`) and its LICENSE from the author's repository and changes
one thing, for the host as it is since 1.0 (#139): the output is not clamped to 16 bits, and the dry part is
multiplied in 64 bits. A module's sum can be over 32767 before MASTER turns it down (the host clamps after
MASTER), so a big chord was cut flat by the clamp, and an input past 65535 wrapped round in `l * c.dry`. With the
change MIX 0 is the input bit for bit at any level. Meant to go upstream.

Build: `python3 tools/hbmod.py modules/freeverb` (-> `build/modules/freeverb.dock`). The author's DSP tests, from
the repository's root: `FM1_DOCK=. python3 modules/freeverb/test/test_freeverb.py` (numpy and a C compiler).
