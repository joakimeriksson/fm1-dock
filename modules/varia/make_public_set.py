#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""VARIA's public set: 32 patches, as one VAZP pack (sets/varia-public-32.vaz, sent by send.py) and its list
(sets/varia-public-32.md). All are designed here from neutral defaults field by field, as make_presets.py's are (its
nine among them, with its helpers); two of them (Laser Harp, Laser Ring) are the set owner's own design. Nothing is taken from
any other patch.

    modules/varia/make_public_set.py                 the pack and its list
    modules/varia/make_public_set.py --vap DIR       also each patch as DIR/NN_name.vap (load_check.py, send.py DIR)
    modules/varia/make_public_set.py --check [--wav DIR]
                                                     each patch rendered at C4 by a host build of the engine
                                                     (VA_RENDER: va-fm1's host/va_render.c built with the engine and
                                                     -DVA_RUNTIME_OSC=1): its level against TARGET"""
import argparse
import os
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import make_presets as M  # noqa: E402
from make_presets import PAIR, V, Z, amp, fenv, osc, patch, svf, vcf  # noqa: E402

OUT = HERE / "sets" / "varia-public-32"
TARGET = -24.0                      # dB: each patch's loudest second at C4, velocity 100, held 2 s (--check)
SRC = dict(VELO=1, KEY=2, LFO1=3, LFO2=4, PENV=5, FENV=6, AENV=7, BEND=8, AFT=9, CC1=101)
DST = {d: i + 1 for i, d in enumerate(V.MX_DSTS)}
LFO_FORMS = {f: i for i, f in enumerate(V.LFO_FORMS)}
NOTE = {n: i for i, n in enumerate(V.NOTES)}


def lfo(n, form="TRI", rate=650, **kw):
    """LFO n's fields: form, rate (0.0125 Hz * 2^(rate / 80): 560 1.6 Hz, 650 3.5 Hz, 700 5.3 Hz), then PIT, FLT,
    AMP, PAN, DELAY, FADE, KEY_TRIG, SYNC, NOTE (a name from vapatch.NOTES), STEPS (a list, -72..72)"""
    d = {f"LFO{n}_FORM": LFO_FORMS[form], f"LFO{n}_RATE": rate}
    steps = kw.pop("STEPS", None)
    if "NOTE" in kw:
        kw.update(SYNC=1, NOTE=NOTE[kw["NOTE"]])
    d.update({f"LFO{n}_{k}": v for k, v in kw.items()})
    if steps:
        d.update({f"LFO{n}_NSTEPS": len(steps), f"LFO{n}_STEP_MAX": len(steps) - 1})
        d.update({f"LFO{n}_STEP{i}": v for i, v in enumerate(steps)})
    return d


def penv(depth, a=0, d=400, s=0, r=300):
    """the pitch envelope (ADSR as amp(); depth 12: 2.9 semitones, 25: 6, 50: 12)"""
    return dict(PENV_DEPTH=depth, PENV_T1=a, PENV_T3=d, PENV_L3=s, PENV_T4=r)


def mx(slot, src, *routes):
    """matrix slot 1..4: a source (SRC) and up to four (destination, sens -63..63)"""
    d = {f"MX{slot}_SRC": SRC[src]}
    for k, (dst, sens) in enumerate(routes, 1):
        d.update({f"MX{slot}_DST{k}": DST[dst], f"MX{slot}_SENS{k}": sens})
    return d


def semis(n):
    """a STEP value for n semitones, with the LFO's pitch depth at 80 (24 semitones full scale: the engine's LFO pitch
    law, 37.5 (depth / 100)^2): exact"""
    return round(72 * n / 24)


def with_level(vap, level, name=None, **part):
    """a patch with its common LEVEL (and name, and these fields of each partial it plays) changed"""
    b = bytearray(vap)
    struct.pack_into("<h", b, 20 + 2 * V.COMMON.index("LEVEL"), level)
    if name:
        b[4:20] = name.encode()[:16].ljust(16, b" ")
    for n in range(4):
        at = 20 + 2 * (Z.NC + n * Z.NP)
        if struct.unpack_from("<h", b, at + 2 * V.PARTIAL.index("INCL"))[0]:
            for k, v in part.items():
                struct.pack_into("<h", b, at + 2 * V.PARTIAL.index(k), v)
    return bytes(b)


def own(name):
    """one of make_presets.py's nine"""
    return next(bytes(p) for p in M.PATCHES if p[4:20].decode().strip() == name)


# The set owner's two harps, his own design: a four-partial stereo sync harp, and a square ring-modulated by its
# pitch-swept double octave with the dry square
LASER_HARP = patch("Laser Harp", [
    {"INCL": 1, "VA_FORM": 1, "PIT_CRS": -24, "PAN": -25, "LEVEL_VSENS": 20, "CUTOFF": 511, "POLES": 3,
     "VCF_TYPE": 3, "PENV_DEPTH": 85, "PENV_T2": 797, "PENV_T3": 930, "PENV_T4": 830, "PENV_L1": 511,
     "FENV_DEPTH": 40, "FENV_T2": 460, "FENV_T3": 724, "FENV_T4": 724, "FENV_L1": 1022, "FENV_L2": 229,
     "AENV_T2": 400, "AENV_T3": 643, "AENV_T4": 262, "LFO1_NSTEPS": 16, "LFO2_NSTEPS": 16,
     "MX1_SRC": 101, "MX1_DST1": 4, "MX1_SENS1": 10},
    {"INCL": 1, "VA_FORM": 1, "PWM_DEPTH": -5, "PIT_CRS": -24, "PAN": -25, "LEVEL_VSENS": 20,
     "CUTOFF": 511, "POLES": 3, "VCF_TYPE": 3, "PENV_T3": 930, "PENV_T4": 830, "FENV_DEPTH": 40,
     "FENV_T2": 460, "FENV_T3": 724, "FENV_T4": 724, "FENV_L1": 1022, "FENV_L2": 229, "AENV_T2": 400,
     "AENV_T3": 643, "AENV_T4": 262, "LFO1_NSTEPS": 16, "LFO2_RATE": 420, "LFO2_NSTEPS": 16,
     "MX1_SRC": 101, "MX1_DST1": 4, "MX1_SENS1": 10},
    {"INCL": 1, "VA_FORM": 1, "PIT_CRS": -24, "PIT_FINE": -5, "LEVEL": 100, "PAN": 25,
     "LEVEL_VSENS": 20, "SVF_TYPE": 5, "CUTOFF": 670, "CUTOFF_KF": -100, "VCF_TYPE": 3,
     "PENV_DEPTH": 85, "PENV_T3": 930, "PENV_T4": 830, "PENV_L1": 511, "FENV_DEPTH": 35, "FENV_T3": 724,
     "FENV_T4": 724, "FENV_L1": 1022, "FENV_L3": 47, "AENV_T2": 400, "AENV_T3": 400, "AENV_T4": 400,
     "LFO1_NSTEPS": 16, "LFO2_NSTEPS": 16, "MX1_SRC": 101, "MX1_DST1": 4, "MX1_SENS1": 10},
    {"INCL": 1, "VA_FORM": 1, "PIT_CRS": -12, "PIT_FINE": -5, "LEVEL": 90, "PAN": 25, "LEVEL_VSENS": 20,
     "SVF_TYPE": 5, "CUTOFF": 670, "CUTOFF_KF": -100, "POLES": 3, "VCF_TYPE": 3, "PENV_T3": 930,
     "PENV_T4": 830, "FENV_DEPTH": 35, "FENV_T3": 724, "FENV_T4": 724, "FENV_L1": 1022, "FENV_L3": 47,
     "AENV_T2": 400, "AENV_T3": 400, "AENV_T4": 400, "LFO1_NSTEPS": 16, "LFO2_NSTEPS": 16,
     "MX1_SRC": 101, "MX1_DST1": 4, "MX1_SENS1": 10},
], LEVEL=59, OCTAVE=1, ANALOG_FEEL=1, PAIR12=1, PAIR34=1, PHASE_LOCK=0, PORTA_TIME=73)
LASER_RING = patch("Laser Ring", [
    {"INCL": 1, "VA_FORM": 1, "WAV_GAIN": 3, "LEVEL_VSENS": 50, "FMODE": 0, "CUTOFF": 880, "RESO": 120,
     "VCF_TYPE": 1, "ADSR": 0, "AENV_T2": 250, "AENV_T4": 220, "LFO1_NSTEPS": 16, "LFO2_RATE": 180,
     "LFO2_NSTEPS": 16, "MX1_SRC": 101, "MX2_SRC": 9, "MX3_SRC": 102, "MX4_SRC": 104},
    {"INCL": 1, "VA_FORM": 1, "PW": 50, "PWM_DEPTH": 47, "WAV_GAIN": 3, "PIT_CRS": 24,
     "LEVEL_VSENS": 50, "FMODE": 0, "CUTOFF": 880, "RESO": 120, "VCF_TYPE": 1, "ADSR": 0,
     "PENV_DEPTH": 100, "PENV_T1": 300, "PENV_L0": 300, "AENV_T2": 250, "AENV_T4": 220,
     "LFO1_NSTEPS": 16, "LFO2_RATE": 180, "LFO2_NSTEPS": 16, "MX1_SRC": 101, "MX2_SRC": 9,
     "MX3_SRC": 102, "MX4_SRC": 104},
    {"WAV_GAIN": 1, "LEVEL_VSENS": 50, "FMODE": 0, "POLES": 2, "ADSR": 0, "AENV_T2": 400,
     "AENV_T3": 400, "AENV_T4": 150, "LFO1_NSTEPS": 16, "LFO2_NSTEPS": 16, "MX1_SRC": 101, "MX2_SRC": 9,
     "MX3_SRC": 102, "MX4_SRC": 104},
    {"WAV_GAIN": 1, "LEVEL_VSENS": 50, "FMODE": 0, "POLES": 2, "ADSR": 0, "AENV_T2": 400,
     "AENV_T3": 400, "AENV_T4": 150, "LFO1_NSTEPS": 16, "LFO2_NSTEPS": 16, "MX1_SRC": 101, "MX2_SRC": 9,
     "MX3_SRC": 102, "MX4_SRC": 104},
], LEVEL=127, PAIR12=2, RING_OSC1=110, PORTA_TIME=73)


# 16 steps, -72..72, one a sixteenth (the LFO synced to a whole note)
GATE = [72, -72, 72, 72, -72, 72, -72, 72, 72, -72, 72, -72, 72, 72, -72, -40]
MELODY = [semis(n) for n in (0, 12, 7, 3, 10, 7, 12, 15, 0, 12, 7, 5, 10, 7, 3, 7)]
ACCENT = [60, -20, 10, -30, 50, -20, 0, -30, 60, -20, 10, -30, 50, 0, 30, 10]

# (type, description, patch)
SET = [
    # -- basses
    ("bass", "Round saw bass through the ladder filter, a short envelope bite", own("Saw Bass")),
    ("bass", "Sine sub with a soft triangle an octave up for definition on small speakers",
     patch("Sub Bass", [{**osc("SIN"), **svf("LPF", 1023), **amp(0, 500, 1023, 160)},
                        {**osc("TRI", PIT_CRS=12, LEVEL=60), **svf("LPF", 700), **amp(0, 380, 300, 140)}])),
    ("bass", "Mono resonant saw line with glide; the filter envelope snaps on each new note",
     patch("Acid Line", [{**osc("SAW"), **vcf("VCF1", 380, 720), **fenv(52, d=260, s=0, r=120),
                          **amp(0, 500, 1023, 90), "CUTOFF_VSENS": 30}],
           MONO=1, LEGATO=1, PORTA_SW=1, PORTA_TIME=35)),
    ("bass", "Hollow square pluck with a sine sub, quick decay",
     patch("Pluck Bass", [{**osc("SQR", PW=56), **vcf("P5", 330, 300), **fenv(46, d=220, s=0, r=120),
                           **amp(0, 420, 250, 120), "WAV_GAIN": 4},
                          {**osc("SIN", PIT_CRS=-12, LEVEL=90), **svf("LPF", 1023), **amp(0, 520, 400, 120)}])),
    ("bass", "Hard-synced saw whose slave pitch drops on every note: a growling bass",
     patch("Sync Bass", [{**osc("SAW", PIT_CRS=12), **vcf("VCF1", 560, 250), **penv(30, d=330, s=120),
                          **fenv(25, d=350, s=200), **amp(0, 500, 1023, 140)},
                         {**osc("SQR"), **vcf("VCF1", 560, 250), **amp(0, 500, 1023, 140)}],
           PAIR12=PAIR["SYNC"])),
    ("bass", "STEP LFO cutoff pattern, a sixteenth a step at the tempo (hold a note)", own("Step Bass")),
    # -- leads
    ("lead", "Two detuned saws, mono with glide and a delayed vibrato",
     patch("Mono Saw Lead", [{**osc("SAW", PIT_FINE=7), **vcf("VCF1", 690, 220), **fenv(20, d=450, s=300),
                              **amp(0, 500, 1023, 220), **lfo(1, "TRI", 680, PIT=6, DELAY=420, FADE=300)},
                             {**osc("SAW", PIT_FINE=-7), **vcf("VCF1", 690, 220), **fenv(20, d=450, s=300),
                              **amp(0, 500, 1023, 220), **lfo(1, "TRI", 665, PIT=6, DELAY=420, FADE=300)}],
           MONO=1, LEGATO=1, PORTA_SW=1, PORTA_TIME=25)),
    ("lead", "Square lead with slow PWM and a delayed vibrato", own("Pulse Lead")),
    ("lead", "Sync lead: the mod wheel raises the slave's pitch, aftertouch adds vibrato",
     patch("Sync Lead", [{**osc("SAW", PIT_CRS=7), **vcf("MG", 760, 150), **penv(18, d=500, s=0),
                          **amp(0, 500, 1023, 200), **lfo(1, "TRI", 690),
                          **mx(1, "CC1", ("PCH", 45)), **mx(2, "AFT", ("PIT-LFO1", 30))},
                         {**osc("SAW"), **vcf("MG", 760, 150), **amp(0, 500, 1023, 200)}],
           PAIR12=PAIR["SYNC"], MONO=1, LEGATO=1, PORTA_SW=1, PORTA_TIME=20)),
    ("lead", "Soft sine and triangle, a gentle attack and a slow vibrato",
     patch("Soft Sine Lead", [{**osc("SIN"), **svf("LPF", 1023), **amp(60, 500, 1023, 300),
                               **lfo(1, "SIN", 660, PIT=7, DELAY=300, FADE=400)},
                              {**osc("TRI", PIT_CRS=12, LEVEL=55), **svf("LPF", 800), **amp(60, 500, 1023, 300),
                               **lfo(1, "SIN", 660, PIT=7, DELAY=300, FADE=400)}])),
    # -- pads
    ("pad", "Two drifting saws, a slow attack through a soft two-pole filter", own("Warm Pad")),
    ("pad", "Ensemble-like strings: saw plus an octave saw, gently high-passed, slow bow",
     patch("Slow Strings", [{**osc("SAW", PIT_FINE=10), **vcf("JP", 640, 60, poles=2, HPF_CUTOFF=40),
                             **amp(450, 600, 1023, 600), **lfo(1, "SIN", 600, PIT=5)},
                            {**osc("SAW", PIT_CRS=12, PIT_FINE=-10, LEVEL=85),
                             **vcf("JP", 640, 60, poles=2, HPF_CUTOFF=40), **amp(450, 600, 1023, 600),
                             **lfo(1, "SIN", 585, PIT=5)}])),
    ("pad", "Two pulse waves, each width swept by its own slow LFO",
     patch("PWM Pad", [{**osc("SQR", PIT_FINE=5, PWM_DEPTH=45), **vcf("JP", 620, 90, poles=2),
                        **amp(380, 600, 1023, 650), **lfo(2, "TRI", 470)},
                       {**osc("SQR", PIT_FINE=-5, PWM_DEPTH=45), **vcf("JP", 620, 90, poles=2),
                        **amp(380, 600, 1023, 650), **lfo(2, "TRI", 505)}])),
    ("pad", "Resonant saws with a slow filter sweep up and back",
     patch("Sweep Pad", [{**osc("SAW", PIT_FINE=6), **vcf("VCF1", 420, 560), **fenv(28, a=520, d=700, s=600, r=700),
                          **amp(420, 600, 1023, 700), **lfo(1, "TRI", 340, FLT=45)},
                         {**osc("SAW", PIT_FINE=-6), **vcf("VCF1", 420, 560),
                          **fenv(28, a=520, d=700, s=600, r=700), **amp(420, 600, 1023, 700),
                          **lfo(1, "TRI", 340, FLT=45)}])),
    ("pad", "SuperSAW strings: one partial, a wide detune", own("Super Strings")),
    # -- brass, supersaw
    ("brass", "Two saws, the filter opening on the attack", own("Brass Stab")),
    ("brass", "Slow brass swell: the filter rises after the note starts; velocity opens it further",
     patch("Soft Brass", [{**osc("SAW", PIT_FINE=5), **vcf("VCF1", 360, 120), **fenv(36, a=330, d=600, s=620, r=400),
                           **amp(200, 500, 960, 380), "CUTOFF_VSENS": 25},
                          {**osc("SAW", PIT_FINE=-5), **vcf("VCF1", 360, 120),
                           **fenv(36, a=330, d=600, s=620, r=400), **amp(200, 500, 960, 380), "CUTOFF_VSENS": 25}])),
    ("supersaw", "Bright SuperSAW chord stab with a falling filter",
     patch("Saw Anthem", [{**dict(INCL=1, OSC_KIND=1, SSAW_DETUNE=90), **svf("LPF", 760, 80),
                           **fenv(22, d=520, s=300), **amp(0, 620, 880, 380)}])),
    # -- keys, plucks, bells
    ("keys", "Electric-piano-like: a sine body and an octave saw tine that barks with velocity and fades fast",
     patch("Tine Keys", [{**osc("SIN"), **svf("LPF", 1023), **amp(0, 900, 0, 420), "LEVEL_VSENS": 30},
                         {**osc("SAW", PIT_CRS=12, LEVEL=70), **svf("LPF", 480, 60), **fenv(40, d=260, s=0, r=200),
                          **amp(0, 360, 0, 200), "LEVEL_VSENS": 60}])),
    ("pluck", "Saw and square through a resonant filter that closes fast: a poly pluck",
     patch("Poly Pluck", [{**osc("SAW"), **vcf("JP", 430, 260), **fenv(46, d=280, s=0, r=300),
                           **amp(0, 520, 0, 380), "WAV_GAIN": 4},
                          {**osc("SQR", PIT_FINE=8, LEVEL=90), **vcf("JP", 430, 260), **fenv(46, d=280, s=0, r=300),
                           **amp(0, 520, 0, 380), "WAV_GAIN": 4}])),
    ("pluck", "Triangle mallet with a two-octave overtone that dies first",
     patch("Mallet", [{**osc("TRI", WAV_GAIN=4), **svf("LPF", 1023), **amp(0, 430, 0, 300)},
                      {**osc("SIN", PIT_CRS=24, LEVEL=70), **svf("LPF", 1023), **amp(0, 180, 0, 120)}])),
    ("bell", "Sine cross-modulated by a triangle a twelfth above: glassy", own("Glass Bell")),
    ("keys", "Triangle ring-modulated by its octave sine, short sustain", own("Ring Keys")),
    ("bell", "Ring modulation at a non-harmonic ratio with some dry sine: a long, clangy bell",
     patch("Ring Bell", [{**osc("SIN"), **svf("LPF", 1023), **amp(0, 820, 0, 780)},
                         {**osc("SIN", PIT_CRS=9, PIT_FINE=31), **svf("LPF", 1023), **amp(0, 640, 0, 700)}],
           PAIR12=PAIR["RING"], RING_OSC1=50)),
    # -- the set owner's harps
    ("laser", "Four-partial stereo sync harp: the synced partials' pitch and the filters sweep on each note",
     LASER_HARP),
    ("laser", "Square ring-modulated by its pitch-swept double octave, with the dry square",
     LASER_RING),
    # -- effects, arps, showcases
    ("fx", "The synced partial's pitch sweeps down onto a fifth above: a sync sweep", own("Sync Sweep")),
    ("fx", "A fast pitch dive on a synced saw: a zap",
     patch("Laser Zap", [{**osc("SAW", PIT_CRS=24), **vcf("VCF1", 900, 150), **penv(55, d=240, s=0),
                          **amp(0, 450, 0, 240), "WAV_GAIN": 4},
                         {**osc("TRI"), **vcf("VCF1", 900, 150), **amp(0, 450, 0, 240)}],
           PAIR12=PAIR["SYNC"])),
    ("fx", "Noise ring-modulated by a square, a random band-pass: computer chatter",
     patch("Ring Noise", [{**osc("SQR"), **svf("BPF", 700, 400), **amp(0, 600, 800, 350),
                           **lfo(1, "S&H", 720, FLT=40)},
                          {**dict(INCL=1, OSC_KIND=2), **svf("BPF", 700, 400), **amp(0, 600, 800, 350)}],
           PAIR12=PAIR["RING"], RING_OSC1=40)),
    ("arp", "STEP LFO on the amp: a rhythmic gate, a sixteenth a step (hold a chord)",
     patch("Step Gate", [{**osc("SAW", PIT_FINE=6), **vcf("JP", 640, 160, poles=2), **amp(0, 500, 1023, 200),
                          **lfo(1, "STEP", NOTE="1", AMP=100, KEY_TRIG=1, STEPS=GATE)},
                         {**osc("SAW", PIT_FINE=-6), **vcf("JP", 640, 160, poles=2), **amp(0, 500, 1023, 200),
                          **lfo(1, "STEP", NOTE="1", AMP=100, KEY_TRIG=1, STEPS=GATE)}])),
    ("showcase", "STEP LFO showcase: a 16-step melody on pitch, a second STEP LFO accents the filter",
     patch("Step Melody", [{**osc("SQR", PW=50), **vcf("VCF1", 520, 380), **amp(0, 500, 1023, 200),
                            **lfo(1, "STEP", NOTE="1", PIT=80, KEY_TRIG=1, STEPS=MELODY),
                            **lfo(2, "STEP", NOTE="1", FLT=50, KEY_TRIG=1, STEPS=ACCENT)}])),
    ("showcase", "Matrix showcase: velocity opens the filter, the mod wheel adds a filter wobble, aftertouch "
                 "vibrato, LFO2 pans and sweeps the pulse width, the octave partial follows the keys",
     patch("Matrix Morph", [{**osc("SAW"), **vcf("VCF1", 470, 300), **fenv(20, d=500, s=400), **amp(10, 500, 1023, 400),
                             **lfo(1, "TRI", 640), **lfo(2, "SIN", 420),
                             **mx(1, "VELO", ("CUT", 35)), **mx(2, "CC1", ("FLT-LFO1", 50)),
                             **mx(3, "AFT", ("PIT-LFO1", 30)), **mx(4, "LFO2", ("PAN", -40))},
                            {**osc("SQR", PIT_FINE=4), **vcf("VCF1", 470, 300), **fenv(20, d=500, s=400),
                             **amp(10, 500, 1023, 400), **lfo(1, "TRI", 640), **lfo(2, "SIN", 380),
                             **mx(1, "VELO", ("CUT", 35)), **mx(2, "CC1", ("FLT-LFO1", 50)),
                             **mx(3, "LFO2", ("PW", 40), ("PAN", 40))},
                            {**osc("TRI", PIT_CRS=12, LEVEL=80), **svf("LPF", 1023), **amp(10, 500, 1023, 400),
                             **mx(1, "KEY", ("LEV", -30)), **mx(2, "AENV", ("PAN", 20))}])),
]


# each patch's common LEVEL, so that they sound equally loud at C4 (--check: within 1 dB of TARGET)
LEVELS = {
    "Saw Bass": 107, "Sub Bass": 78, "Acid Line": 103, "Pluck Bass": 120,
    "Sync Bass": 85, "Step Bass": 126, "Mono Saw Lead": 78, "Pulse Lead": 101,
    "Sync Lead": 60, "Soft Sine Lead": 77, "Warm Pad": 70, "Slow Strings": 70,
    "PWM Pad": 67, "Sweep Pad": 89, "Super Strings": 85, "Brass Stab": 89,
    "Soft Brass": 72, "Saw Anthem": 91, "Tine Keys": 97, "Poly Pluck": 88,
    "Mallet": 94, "Glass Bell": 91, "Ring Keys": 85, "Ring Bell": 127,
    "Laser Harp": 70, "Laser Ring": 97, "Sync Sweep": 82, "Laser Zap": 104,
    "Ring Noise": 105, "Step Gate": 71, "Step Melody": 119, "Matrix Morph": 88,
}


def vaps():
    return [with_level(p, LEVELS.get(name_of(p), 100)) for _, _, p in SET]


def name_of(vap):
    return vap[4:20].decode().strip()


def partials(vap):
    _, f = Z.fields(vap)
    return sum(f[Z.NC + i * Z.NP + V.PARTIAL.index("INCL")] for i in range(4))


def loudness(wav):
    """dB: the loudest second's RMS (both channels), in 0.1 s steps"""
    import numpy as np
    from scipy.io import wavfile
    sr, d = wavfile.read(wav)
    x = d.astype(np.float64) / 32768
    p = (x ** 2).mean(axis=1)
    w = int(sr)
    c = np.concatenate([[0], np.cumsum(p)])
    best = max((c[i + w] - c[i]) / w for i in range(0, len(p) - w, sr // 10))
    return 10 * np.log10(best + 1e-12)


def check(wavdir=None):
    render = os.environ.get("VA_RENDER")
    if not render:
        sys.exit("--check: VA_RENDER, a host renderer of the engine (see the docstring)")
    with tempfile.TemporaryDirectory() as td:
        for n, ((kind, _, _), vap) in enumerate(zip(SET, vaps()), 1):
            f = Path(td) / "p.vap"
            f.write_bytes(vap)
            w = Path(wavdir or td) / f"{n:02d}_{slug(name_of(vap))}.wav"
            subprocess.run([render, str(f), str(w), "--note", "60", "--hold", "2", "--dur", "3"], check=True,
                           capture_output=True)
            db = loudness(w)
            lev = struct.unpack_from("<h", vap, 20)[0]
            print(f"{n:2} {name_of(vap):16} {kind:8} {partials(vap)}P  {db:6.1f} dB ({db - TARGET:+.1f})  LEVEL {lev}"
                  f" -> {min(127, round(lev * 10 ** ((TARGET - db) / 40)))}")


def slug(s):
    return re.sub(r"[^\w]+", "_", s).strip("_")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--vap", help="also each patch as DIR/NN_name.vap")
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--wav", help="--check: keep the renders in DIR")
    a = ap.parse_args()
    ps = vaps()
    assert len(ps) == 32 and len({name_of(p) for p in ps}) == 32
    for p in ps:
        assert len(p) == V.SIZE and Z.decode(Z.record(p)) == p
    if a.check:
        return check(a.wav)
    OUT.parent.mkdir(exist_ok=True)
    blob = Z.pack(ps)
    OUT.with_suffix(".vaz").write_bytes(blob)
    rows = "\n".join(f"| {n} | {name_of(p)} | {kind} | {partials(p)} | {desc} |"
                     for n, ((kind, desc, _), p) in enumerate(zip(SET, ps), 1))
    OUT.with_suffix(".md").write_text(
        "# VARIA public set (32 patches)\n\n"
        "`varia-public-32.vaz`: one VAZP pack, generated by `make_public_set.py`. It replaces the set in VARIA's banks:\n\n"
        "    modules/varia/send.py modules/varia/sets/varia-public-32.vaz           # to the FM-1 / SMK-37\n"
        "    modules/varia/send.py modules/varia/sets/varia-public-32.vaz --emu     # in fm1-emu\n\n"
        "Original material, released under this repository's license (GPL-3.0-only). Every patch was designed for "
        "VARIA from neutral defaults, field by field (nine of them are VARIA's own, from `make_presets.py`; the two "
        "harps, 25 and 26, are the set owner's own design). No patch is taken from, or starts from, any factory "
        "or third-party patch. VARIA has no effects: every patch is made to sound good dry. Levels are matched at C4 "
        "(each patch's loudest second within about 1 dB).\n\n"
        "| # | Name | Type | Partials | Description |\n| --- | --- | --- | --- | --- |\n" + rows + "\n")
    if a.vap:
        d = Path(a.vap)
        d.mkdir(parents=True, exist_ok=True)
        for n, p in enumerate(ps, 1):
            (d / f"{n:02d}_{slug(name_of(p))}.vap").write_bytes(p)
    print(f"{OUT.with_suffix('.vaz')}: {len(ps)} patches, {len(blob)} B")


if __name__ == "__main__":
    main()
