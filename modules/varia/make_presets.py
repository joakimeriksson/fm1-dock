#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""VARIA's own patches (-> varia_presets.h), designed here from neutral defaults field by field: not taken from any
existing tone. The fields are the engine's (engine/va_patch.h, from va-fm1's tools/vapatch.py, copied by take.py).
    modules/varia/make_presets.py"""
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE / "tools"))
import vapatch as V  # noqa: E402
import vapz as Z  # noqa: E402

COMMON = dict(LEVEL=100, BEND_UP=2, BEND_DW=2, UNISON_SIZE=4, UNISON_DETN=20, RING12=127, RING34=127,
              XMOD12_DEPTH=1200, XMOD34_DEPTH=1200, XMOD_OSC1=127, XMOD_OSC3=127, PHASE_LOCK=1)
PART = dict(PW=64, SSAW_DETUNE=64, FAT=64, OSC_ATT=255, WAV_GAIN=3, RX_BEND=1, LEVEL=127, RX_EXPR=1, RX_HOLD=1,
            FMODE=1, SVF_TYPE=1, CUTOFF=1023, CUTOFF_KF_BP=60, POLES=4, ADSR=1, AENV_T4=300, AENV_L1=1023,
            AENV_L2=1023, AENV_L3=1023, EQ_LO_FREQ=200, EQ_MID_FREQ=1000, EQ_MID_Q=10, EQ_HI_FREQ=2000, DLY_NOTE=12,
            RANGE=1, KRANGE_UP=127, VRANGE_LO=1, VRANGE_UP=127, LFO1_FORM=1, LFO1_RATE=650, LFO1_NOTE=12,
            LFO1_STEP_MAX=15, LFO2_FORM=1, LFO2_RATE=650, LFO2_NOTE=12, LFO2_STEP_MAX=15)
FORMS = {f: i for i, f in enumerate(V.VA_FORMS)}
SVF = {t: i for i, t in enumerate(V.SVF_TYPES)}
VCF = {t: i for i, t in enumerate(V.VCF_TYPES)}
PAIR = {t: i for i, t in enumerate(V.PAIRS)}


def osc(form="SAW", **kw):
    d = dict(INCL=1, OSC_KIND=0, VA_FORM=FORMS[form])
    d.update(kw)
    return d


def vcf(model="VCF1", cut=1023, reso=0, poles=4, **kw):
    d = dict(FMODE=1, VCF_TYPE=VCF[model], CUTOFF=cut, RESO=reso, POLES=poles)
    d.update(kw)
    return d


def svf(kind="LPF", cut=1023, reso=0, poles=2, **kw):
    d = dict(FMODE=0, SVF_TYPE=SVF[kind], CUTOFF=cut, RESO=reso, POLES=poles)
    d.update(kw)
    return d


def amp(a=0, d=500, s=1023, r=300):            # ADSR: attack T1, decay T3, sustain L3, release T4
    return dict(AENV_T1=a, AENV_T3=d, AENV_L3=s, AENV_T4=r)


def fenv(depth, a=0, d=400, s=0, r=300):
    return dict(FENV_DEPTH=depth, FENV_T1=a, FENV_T3=d, FENV_L3=s, FENV_T4=r)


def patch(name, parts, mfx=None, **common):
    """a VAP3: the common fields, up to four partials, and the MFX (vapatch.mfx_fields; none: off)"""
    c = dict(COMMON, **common)
    vals = [int(c.get(k, 0)) for k in V.COMMON]
    for n in range(4):
        p = dict(PART, **parts[n]) if n < len(parts) and parts[n] else dict(PART)
        vals += [int(p.get(k, 0)) for k in V.PARTIAL]
    vals += list(mfx) if mfx else [0] * len(V.MFX)
    return V.MAGIC + name.encode()[:16].ljust(16, b" ") + struct.pack(f"<{len(vals)}h", *vals)


# Step Bass's cutoff pattern (16 steps, -72..72; the LFO synced to a whole note: one step a sixteenth): accents
# on the beats, a rising run into the next bar
STEP_BASS = [72, -40, 10, -72, 54, -40, 20, -60, 72, -30, -72, 30, 0, 24, 48, 66]

PATCHES = [
    patch("Saw Bass", [{**osc("SAW"), **vcf("VCF1", 520, 300), **fenv(38, d=380, s=250, r=200), **amp(0, 500, 900, 180)}]),
    patch("Warm Pad", [{**osc("SAW", PIT_FINE=8), **vcf("JP", 560, 150, poles=2), **amp(600, 600, 1023, 650),
                        "LFO1_FORM": 1, "LFO1_RATE": 560, "LFO1_PIT": 4},
                       {**osc("SAW", PIT_FINE=-8), **vcf("JP", 560, 150, poles=2), **amp(600, 600, 1023, 650),
                        "LFO1_FORM": 1, "LFO1_RATE": 530, "LFO1_PIT": 4}]),
    patch("Pulse Lead", [{**osc("SQR", PW=48, PWM_DEPTH=20), **vcf("MG", 640, 450), **fenv(25, d=450, s=300),
                          **amp(0, 500, 1023, 250), "LFO2_FORM": 1, "LFO2_RATE": 600,
                          "LFO1_FORM": 0, "LFO1_RATE": 640, "LFO1_PIT": 5, "LFO1_DELAY": 500, "LFO1_FADE": 300}]),
    patch("Super Strings", [{**dict(INCL=1, OSC_KIND=1, SSAW_DETUNE=72), **svf("LPF", 620, 100),
                             **amp(520, 500, 1000, 600)}]),
    patch("Sync Sweep", [{**osc("SAW", PIT_CRS=7), **vcf("VCF1", 700, 200), **amp(0, 500, 1023, 300),
                          "PENV_DEPTH": 40, "PENV_T1": 0, "PENV_T3": 700, "PENV_L3": 0},
                         {**osc("SQR"), **vcf("VCF1", 700, 200), **amp(0, 500, 1023, 300)}], PAIR12=PAIR["SYNC"]),
    patch("Glass Bell", [{**osc("SIN"), **svf("LPF", 900), **amp(0, 780, 0, 700)},
                         {**osc("TRI", PIT_CRS=19), **svf("LPF", 900), **amp(0, 780, 0, 700)}],
          PAIR12=PAIR["XMOD"], XMOD12_DEPTH=700),
    patch("Brass Stab", [{**osc("SAW", PIT_FINE=6), **vcf("VCF1", 420, 250), **fenv(45, a=150, d=450, s=500),
                          **amp(120, 400, 850, 300)},
                         {**osc("SAW", PIT_FINE=-6), **vcf("VCF1", 420, 250), **fenv(45, a=150, d=450, s=500),
                          **amp(120, 400, 850, 300)}]),
    patch("Step Bass", [{**osc("SAW"), **vcf("VCF1", 420, 520), **amp(0, 600, 1000, 160),
                         "LFO1_FORM": 10, "LFO1_SYNC": 1, "LFO1_NOTE": 18, "LFO1_FLT": 62, "LFO1_KEY_TRIG": 1,
                         "LFO1_NSTEPS": 16, "LFO1_STEP_MAX": 15,
                         **{f"LFO1_STEP{i}": v for i, v in enumerate(STEP_BASS)}}]),
    patch("Ring Keys", [{**osc("TRI", WAV_GAIN=4), **svf("LPF", 800), **amp(0, 650, 300, 400)},
                        {**osc("SIN", PIT_CRS=12, WAV_GAIN=4), **svf("LPF", 800), **amp(0, 650, 300, 400)}],
          PAIR12=PAIR["RING"], RING_OSC1=60),
]


def main():
    for p in PATCHES:
        assert len(p) == V.SIZE
    # as VAZ records (the fields that differ from VAZ_DEFAULT): the module decodes the one it loads
    recs = [Z.record(bytes(p)) for p in PATCHES]
    for p, r in zip(PATCHES, recs):
        assert Z.decode(r) == bytes(p)
    blob, at = b"".join(recs), [0]
    for r in recs:
        at.append(at[-1] + len(r))
    (HERE / "varia_presets.h").write_text(
        "/* SPDX-License-Identifier: GPL-3.0-only */\n/* VARIA's own patches: generated by make_presets.py (VAZ records) */\n"
        f"#define VARIA_N_PRESETS {len(PATCHES)}\n"
        f"static const uint16_t VARIA_PRESET_AT[VARIA_N_PRESETS + 1] = {{{', '.join(map(str, at))}}};\n"
        f"static const uint8_t VARIA_PRESETS_Z[{len(blob)}] = {{{', '.join(map(str, blob))}}};\n")
    print(f"varia_presets.h: {len(PATCHES)} patches, {len(blob)} bytes")


if __name__ == "__main__":
    main()
