#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""VARIA's MFX set: 24 patches made to show the built-in effects (VARIA 0.2: one MFX a patch), as one VAZP pack
(sets/varia-mfx-24.vaz, sent by send.py) and its list (sets/varia-mfx-24.md). Every patch is designed here from
neutral defaults, field by field, with make_presets.py's and make_public_set.py's helpers; nothing is taken from, or
starts from, any other patch, factory tone or tone library.

    modules/varia/make_mfx_set.py                 the pack and its list
    modules/varia/make_mfx_set.py --vap DIR       also each patch as DIR/NN_name.vap (load_check.py, send.py DIR)

A set of its own, not added to the public 56 (a set holds 64 at most, and the songs play the public set's numbers;
OWN 1..9 stay as they are): send it in place of the public set, or a few of its .vap after it."""
import argparse
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from make_presets import PAIR, V, Z, amp, fenv, osc, patch, svf, vcf  # noqa: E402
from make_public_set import lfo, mx, penv, name_of, partials, with_level  # noqa: E402

OUT = HERE / "sets" / "varia-mfx-24"
M = V.mfx_fields
NOTE = {n: i + 1 for i, n in enumerate(V.NOTES)}   # an MFX SYNC value: the note value's index + 1 (0: off)


def ring_ratio(r):
    """RINGMOD's FREQ for a ratio to the note (TRACK on): 2^((v - 64) * 3 / 64)"""
    import math
    return max(0, min(127, round(64 + math.log2(r) * 64 / 3)))


SET = [
    # -- driven basses and acid
    ("bass", "DRIVE", "Acid line through a soft tube-like drive: the resonance squeals, the drive fattens it; mono, glide",
     patch("Driven Acid", [{**osc("SAW"), **vcf("VCF1", 300, 800), **fenv(56, d=240, s=0, r=110),
                            **amp(0, 500, 1023, 90), "CUTOFF_VSENS": 34}],
           mfx=M("DRIVE", DRIVE=84, TONE=74, LEVEL=54), MONO=1, LEGATO=1, PORTA_SW=1, PORTA_TIME=32)),
    ("bass", "DRIVE", "A square and its sub an octave down through an asymmetric (TUBE) drive: a warm growling bass",
     patch("Tube Bass", [{**osc("SQR", PW=52), **vcf("P5", 360, 260), **fenv(40, d=300, s=150, r=120),
                          **amp(0, 500, 1023, 120)},
                         {**osc("SIN", PIT_CRS=-12, LEVEL=110), **svf("LPF", 1023), **amp(0, 500, 1023, 120)}],
           mfx=M("DRIVE", DRIVE=60, TONE=58, LEVEL=54, CURVE=2), MONO=1)),
    ("bass", "DRIVE", "Square acid clipped hard (HARD): the fizz of a pedal, darkened by the tone; mono, short glide",
     patch("Fuzz Acid", [{**osc("SQR", PW=60), **vcf("MG", 330, 700), **fenv(50, d=200, s=0, r=100),
                          **amp(0, 420, 1023, 90), "CUTOFF_VSENS": 30}],
           mfx=M("DRIVE", DRIVE=70, TONE=52, LEVEL=63, CURVE=1), MONO=1, LEGATO=1, PORTA_SW=1, PORTA_TIME=24)),
    ("bass", "PHASER", "A round saw bass with a slow resonant phaser: the notches sweep through its low mids",
     patch("Phase Bass", [{**osc("SAW", WAV_GAIN=4), **vcf("VCF1", 440, 260), **fenv(30, d=360, s=300, r=140),
                           **amp(0, 500, 1023, 140)}],
           mfx=M("PHASER", RATE=30, DEPTH=100, RESO=88, MANUAL=46, MIX=64))),
    # -- strings and pads
    ("pad", "PHASER", "String machine: two detuned saws, a slow bow, through a slow six-stage phaser",
     patch("Phased Strings", [{**osc("SAW", PIT_FINE=6), **svf("LPF", 600, 20), **amp(650, 600, 1023, 850),
                               **lfo(1, "SIN", 480, PIT=2)},
                              {**osc("SAW", PIT_FINE=-6), **svf("LPF", 600, 20), **amp(650, 600, 1023, 850),
                               **lfo(1, "SIN", 510, PIT=2)}],
           mfx=M("PHASER", RATE=26, DEPTH=110, RESO=70, MANUAL=60, MIX=70))),
    ("pad", "ENSEMBLE", "A saw and its octave, plain and bright, made wide by the three-tap ensemble: string-machine strings",
     patch("Ensemble Strings", [{**osc("SAW"), **svf("LPF", 680, 10, HPF_CUTOFF=50), **amp(500, 600, 1023, 760)},
                                {**osc("SAW", PIT_CRS=12, LEVEL=74), **svf("LPF", 680, 10, HPF_CUTOFF=50),
                                 **amp(500, 600, 1023, 760)}],
           mfx=M("ENSEMBLE", RATE=54, DEPTH=80, MIX=96, SHIMMR=64, SPREAD=110))),
    ("pad", "ENSEMBLE", "A slowly swept pulse pad, dark, the ensemble's shimmer on it: a soft cello-and-viola layer",
     patch("Ensemble Pad", [{**osc("SQR", PW=44), **svf("LPF", 520, 30), **amp(700, 600, 1023, 900),
                             **lfo(2, "TRI", 330), "PWM_DEPTH": 30},
                            {**osc("SAW", PIT_FINE=-9, LEVEL=90), **svf("LPF", 520, 30), **amp(700, 600, 1023, 900)}],
           mfx=M("ENSEMBLE", RATE=46, DEPTH=96, MIX=88, SHIMMR=40, SPREAD=90))),
    ("pad", "CHORUS", "Two pulse waves a few cents apart, a slow filter swell, a wide stereo chorus",
     patch("Chorus Pad", [{**osc("SQR", PW=50, PIT_FINE=4), **vcf("JP", 480, 140, poles=2), **fenv(16, a=700, d=900, s=500),
                           **amp(600, 600, 1023, 800)},
                          {**osc("SQR", PW=36, PIT_FINE=-4), **vcf("JP", 480, 140, poles=2), **fenv(16, a=700, d=900, s=500),
                           **amp(600, 600, 1023, 800)}],
           mfx=M("CHORUS", RATE=48, DEPTH=74, MIX=64, DELAY=46, WIDTH=127))),
    ("pad", "FLANGER", "A SuperSAW pad through a slow flanger with negative feedback: a hollow sweep across the chord",
     patch("Flanged Pad", [{**dict(INCL=1, OSC_KIND=1, SSAW_DETUNE=60), **svf("LPF", 640, 60), **amp(500, 600, 1023, 800)}],
           mfx=M("FLANGER", RATE=18, DEPTH=96, FEEDBK=-44, MANUAL=34, MIX=64))),
    # -- keys
    ("keys", "CHORUS", "Electric-piano-like: a sine body and a soft square tine through a gentle chorus",
     patch("Chorus EP", [{**osc("SIN"), **svf("LPF", 1023), **amp(0, 1000, 400, 400), "LEVEL_VSENS": 30},
                         {**osc("SQR", PW=30, LEVEL=56), **svf("LPF", 540, 40), **fenv(32, d=250, s=100, r=200),
                          **amp(0, 560, 160, 300), "LEVEL_VSENS": 70}],
           mfx=M("CHORUS", RATE=58, DEPTH=54, MIX=58, DELAY=36, WIDTH=110))),
    ("keys", "TREMOLO", "A triangle-and-sine electric piano with a stereo-free tremolo at 5 Hz: the amp's wobble",
     patch("Tremolo EP", [{**osc("TRI"), **svf("LPF", 1023), **amp(0, 1000, 420, 420), "LEVEL_VSENS": 30},
                          {**osc("SIN", PIT_CRS=12, LEVEL=48), **svf("LPF", 1023), **amp(0, 500, 120, 300),
                           "LEVEL_VSENS": 70}],
           mfx=M("TREMOLO", RATE=98, DEPTH=72, SHAPE=0))),
    ("keys", "AUTOPAN", "Bright pluck keys panned side to side a quarter note at a time (synced to the tempo)",
     patch("Pan Keys", [{**osc("SAW", WAV_GAIN=4), **vcf("JP", 520, 160), **fenv(40, d=300, s=0, r=260),
                         **amp(0, 600, 0, 360)},
                        {**osc("SQR", PIT_CRS=12, LEVEL=70), **vcf("JP", 520, 160), **fenv(40, d=300, s=0, r=260),
                         **amp(0, 600, 0, 360)}],
           mfx=M("AUTOPAN", DEPTH=110, SHAPE=0, SYNC=NOTE["1/2"]))),
    ("keys", "CHORUS", "A narrow pulse, plucked and nasal, through a fast shallow chorus: a clavinet-ish rhythm part",
     patch("Chorus Clav", [{**osc("SQR", PW=22, WAV_GAIN=4), **vcf("MG", 560, 240), **fenv(36, d=180, s=60, r=90),
                            **amp(0, 300, 200, 90), "CUTOFF_VSENS": 40}],
           mfx=M("CHORUS", RATE=84, DEPTH=30, MIX=56, DELAY=20, WIDTH=90))),
    ("pluck", "AUTOPAN", "A short saw pluck auto-panned in eighths: play it from PLAY's sequencer or the arp",
     patch("Pan Pluck", [{**osc("SAW", PIT_FINE=6), **vcf("VCF1", 400, 300), **fenv(50, d=200, s=0, r=200),
                          **amp(0, 420, 0, 240)},
                         {**osc("SAW", PIT_FINE=-6), **vcf("VCF1", 400, 300), **fenv(50, d=200, s=0, r=200),
                          **amp(0, 420, 0, 240)}],
           mfx=M("AUTOPAN", DEPTH=100, SHAPE=1, SYNC=NOTE["1/4"]))),
    ("pad", "TREMOLO", "A saw pad chopped by a square tremolo in sixteenths (synced): a trance gate",
     patch("Gate Pad", [{**osc("SAW", PIT_FINE=8), **vcf("JP", 600, 120), **amp(10, 600, 1023, 300)},
                        {**osc("SAW", PIT_FINE=-8), **vcf("JP", 600, 120), **amp(10, 600, 1023, 300)}],
           mfx=M("TREMOLO", DEPTH=127, SHAPE=2, SYNC=NOTE["1/16"]))),
    # -- lo-fi leads
    ("lead", "CRUSH", "A square lead crushed to 8 bits at a quarter of the rate: a game console's lead; mono, glide",
     patch("Crushed Lead", [{**osc("SQR", PW=56), **vcf("MG", 760, 200), **amp(0, 500, 1023, 180),
                             **lfo(1, "TRI", 640, PIT=4, DELAY=400, FADE=300)}],
           mfx=M("CRUSH", BITS=8, DOWN=4, MIX=127, TONE=110), MONO=1, LEGATO=1, PORTA_SW=1, PORTA_TIME=20)),
    ("lead", "CRUSH", "A two-saw lead through 10 bits and a halved rate, the top softened: lo-fi and gritty",
     patch("Lo-Fi Saw", [{**osc("SAW", PIT_FINE=10), **vcf("VCF1", 640, 300), **fenv(20, d=400, s=500), **amp(0, 500, 1023, 220)},
                         {**osc("SAW", PIT_FINE=-10), **vcf("VCF1", 640, 300), **fenv(20, d=400, s=500),
                          **amp(0, 500, 1023, 220)}],
           mfx=M("CRUSH", BITS=10, DOWN=2, MIX=110, TONE=84), MONO=1, LEGATO=1)),
    ("lead", "FLANGER", "A sync lead (the slave's pitch falls on each note) through a fed-back flanger",
     patch("Flange Sync", [{**osc("SAW", PIT_CRS=12), **vcf("VCF1", 720, 200), **amp(0, 500, 1023, 220),
                            **penv(30, d=500, s=0)},
                           {**osc("SAW"), **vcf("VCF1", 720, 200), **amp(0, 500, 1023, 220)}],
           mfx=M("FLANGER", RATE=30, DEPTH=80, FEEDBK=50, MANUAL=26, MIX=60), PAIR12=PAIR["SYNC"], MONO=1)),
    # -- sweeps and effects
    ("fx", "FLANGER", "Noise and a low saw swelling through a slow, deeply fed-back flanger: a jet passing over",
     patch("Jet Sweep", [{**dict(INCL=1, OSC_KIND=2, WAV_GAIN=4), **svf("LPF", 800, 100), **amp(800, 600, 1023, 900)},
                         {**osc("SAW", PIT_CRS=-12, LEVEL=80), **svf("LPF", 600, 100), **amp(800, 600, 1023, 900)}],
           mfx=M("FLANGER", RATE=12, DEPTH=110, FEEDBK=58, MANUAL=20, MIX=64))),
    ("fx", "PHASER", "A resonant saw whose phaser sweeps in time (a bar a turn, synced): a filter-free sweep",
     patch("Sync Phase", [{**osc("SAW", PIT_FINE=5), **vcf("VCF1", 820, 100), **amp(200, 600, 1023, 500)},
                          {**osc("SQR", PIT_FINE=-5, LEVEL=90), **vcf("VCF1", 820, 100), **amp(200, 600, 1023, 500)}],
           mfx=M("PHASER", DEPTH=120, RESO=100, SYNC=NOTE["1"], MANUAL=70, MIX=64))),
    # -- ring-modulated bells and clangs
    ("bell", "RINGMOD", "A sine bell ring-modulated at 2.7 times the note (TRACK): inharmonic partials, a long decay",
     patch("Ring Bell FX", [{**osc("SIN"), **svf("LPF", 1023), **amp(0, 800, 0, 760)},
                            {**osc("TRI", PIT_CRS=12, LEVEL=60), **svf("LPF", 1023), **amp(0, 420, 0, 400)}],
           mfx=M("RINGMOD", FREQ=ring_ratio(2.7), MIX=80, TRACK=1))),
    ("bell", "RINGMOD", "A triangle mallet times a carrier at 1.41 the note: a gamelan-like clang",
     patch("Ring Gamelan", [{**osc("TRI", WAV_GAIN=4), **svf("LPF", 1023), **amp(0, 520, 0, 500)}],
           mfx=M("RINGMOD", FREQ=ring_ratio(1.41), MIX=100, TRACK=1))),
    ("fx", "RINGMOD", "A saw pad times a fixed 700 Hz carrier: a metallic, talking-robot drone",
     patch("Ring Drone", [{**osc("SAW"), **vcf("VCF1", 600, 300), **amp(300, 600, 1023, 500),
                           **lfo(1, "SIN", 420, FLT=10)}],
           mfx=M("RINGMOD", FREQ=81, MIX=90, TRACK=0))),
    ("bell", "CRUSH", "A two-sine bell crushed to 7 bits: a toy music box",
     patch("Bit Bell", [{**osc("SIN"), **svf("LPF", 1023), **amp(0, 700, 0, 600)},
                        {**osc("SIN", PIT_CRS=19, LEVEL=70), **svf("LPF", 1023), **amp(0, 360, 0, 300)}],
           mfx=M("CRUSH", BITS=7, DOWN=1, MIX=127, TONE=100))),
]

# each patch's common LEVEL, so they sound about as loud as one another at C4 (and as the public set's 1..32: its
# loudest second -24 dB, varia.wasm). The DRIVE patches keep 100 (the level into the drive is its character) and are
# levelled by the drive's own LEVEL
LEVELS = {
    "Phase Bass": 70, "Phased Strings": 70, "Ensemble Strings": 74, "Ensemble Pad": 93, "Chorus Pad": 80,
    "Flanged Pad": 78, "Chorus EP": 94, "Tremolo EP": 108, "Pan Keys": 80, "Chorus Clav": 108, "Pan Pluck": 127,
    "Gate Pad": 81, "Crushed Lead": 78, "Lo-Fi Saw": 84, "Flange Sync": 70, "Jet Sweep": 75, "Sync Phase": 78,
    "Ring Bell FX": 105, "Ring Gamelan": 94, "Ring Drone": 113, "Bit Bell": 94,
}


def vaps():
    return [with_level(p, LEVELS.get(name_of(p), 100)) for _, _, _, p in SET]


def slug(s):
    return re.sub(r"[^\w]+", "_", s).strip("_")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--vap", help="also each patch as DIR/NN_name.vap")
    a = ap.parse_args()
    ps = vaps()
    assert len(ps) == len(SET) == 24 and len({name_of(p) for p in ps}) == len(ps)
    for p in ps:
        assert len(p) == V.SIZE and Z.decode(Z.record(p)) == p
    blob = Z.pack(ps)
    OUT.with_suffix(".vaz").write_bytes(blob)
    rows = "\n".join(f"| {n} | {name_of(p)} | {kind} | {fx} | {partials(p)} | {desc} |"
                     for n, ((kind, fx, desc, _), p) in enumerate(zip(SET, ps), 1))
    OUT.with_suffix(".md").write_text(
        "# VARIA MFX set (24 patches)\n\n"
        "`varia-mfx-24.vaz`: one VAZP pack, generated by `make_mfx_set.py`, made to show VARIA's built-in effects (MFX,\n"
        "VARIA 0.2 and later: one effect a patch). It replaces the set in VARIA's banks:\n\n"
        "    modules/varia/send.py modules/varia/sets/varia-mfx-24.vaz           # to the FM-1 / SMK-37\n"
        "    modules/varia/send.py modules/varia/sets/varia-mfx-24.vaz --emu     # in fm1-emu\n\n"
        "It is a set of its own: the demo songs play the public set (`varia-public-56.vaz`), so send that one back for\n"
        "them. A VARIA before 0.2 plays these patches without their effects.\n\n"
        "Original material, released under this repository's license (GPL-3.0-only). Every patch was designed for "
        "VARIA from neutral defaults, field by field. No patch is taken from, or starts from, any factory or "
        "third-party patch or tone library. Levels are matched at C4 (each patch's loudest second, with its effect).\n\n"
        "| # | Name | Type | MFX | Partials | Description |\n| --- | --- | --- | --- | --- | --- |\n" + rows + "\n")
    if a.vap:
        d = Path(a.vap)
        d.mkdir(parents=True, exist_ok=True)
        for f in d.glob("*.vap"):
            f.unlink()
        for n, p in enumerate(ps, 1):
            (d / f"{n:02d}_{slug(name_of(p))}.vap").write_bytes(p)
    print(f"{OUT.with_suffix('.vaz')}: {len(ps)} patches, {len(blob)} B")


if __name__ == "__main__":
    main()
