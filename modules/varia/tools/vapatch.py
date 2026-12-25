#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""VARIA's patch: a four-partial virtual-analog voice as raw parameter values, int16 each, enums as small codes.
This is what the engine plays and what a module receives over USB (a .vap; a set of them: tools/vapz.py).

    tools/vapatch.py header                 -> engine/va_patch.h (the field indexes, the MFX types)
    tools/vapatch.py show FILE.vap          a patch's fields that differ from zero
    tools/vapatch.py mfx-json               the MFX types and their parameters, as JSON (docs/varia/vapatch.js's check)

Layout (little endian): "VAP3", name[16], int16 common[NC], int16 partial[4][NP], int16 mfx[NX]. ("VAP2": the same
without the MFX fields, read as MFX off; "VAP1": also without the common part's last four fields, MONO .. PORTA_TIME.)
The MFX fields are VARIA's own (not va-fm1's): the part's effect, its type and six parameters (MFX_TYPES)."""
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# a VA partial's waveform (VA_FORM): the engine draws each at run time (band-limited)
VA_FORMS = ["SAW", "SQR", "TRI", "SIN", "RAMP", "SAWPLS", "TRI2", "TRI3", "SIN2"]
# FMODE 0: the state-variable filter, its type (SVF_TYPE); FMODE 1: the ladder, its model (VCF_TYPE)
SVF_TYPES = ["OFF", "LPF", "BPF", "HPF", "PKG", "LPF2", "LPF3"]
VCF_TYPES = ["VCF1", "JP", "MG", "P5"]
DELAY_MODES = ["NORMAL", "HOLD", "KEYOFF-NORMAL", "KEYOFF-DECAY"]
NOTES = ["1/64T", "1/64", "1/32T", "1/32", "1/16T", "1/32.", "1/16", "1/8T", "1/16.", "1/8", "1/4T", "1/8.",
         "1/4", "1/2T", "1/4.", "1/2", "1T", "1/2.", "1", "2T", "1.", "2", "4"]
LFO_FORMS = ["SIN", "TRI", "SAW-UP", "SAW-DW", "SQR", "RND", "TRP", "S&H", "CHS", "VSIN", "STEP"]
FADE_MODES = ["ON-IN", "ON-OUT", "OFF-IN", "OFF-OUT"]
PAIRS = ["OFF", "SYNC", "RING", "XMOD", "XMOD2"]
# matrix destinations, in the engine's MX_* order; code = index + 1, 0 = none
MX_DSTS = ["PW", "PWM", "PCH", "CUT", "RES", "LEV", "PAN", "ATT", "PIT-LFO1", "PIT-LFO2", "FLT-LFO1",
           "FLT-LFO2", "AMP-LFO1", "AMP-LFO2", "LFO1-RATE", "LFO2-RATE", "SSAW-DETN", "FAT"]
# destinations the engine does not model, kept in the patch as 32 + index (the engine skips them; an editor shows
# them, and a patch saved again keeps them)
MX_X0 = 32
MX_XDSTS = ["PAN-LFO1", "PAN-LFO2", "PIT-ATK", "PIT-DCY", "PIT-REL", "FLT-ATK", "FLT-DCY", "FLT-REL", "AMP-ATK",
            "AMP-DCY", "AMP-REL", "XMOD", "XMOD-OSC1-LEV", "XMOD-OSC2-LEV", "XMOD-OSC3-LEV", "XMOD-OSC4-LEV",
            "RING", "DRY", "CHO", "REV", "FX-CTRL1", "FX-CTRL2", "FX-CTRL3", "FX-CTRL4", "PMT", "FXM",
            "PAN-LFO", "LFO1-DLY", "LFO2-DLY"]
# matrix sources: 1.. as below, CCnn = 100 + nn
SRC = {"VELOCITY": 1, "KEYFOLLOW": 2, "LFO1": 3, "LFO2": 4, "PIT-ENV": 5, "FLT-ENV": 6, "AMP-ENV": 7,
       "BEND": 8, "AFT": 9}

COMMON = ["LEVEL", "OCTAVE", "PIT_CRS", "PIT_FINE", "BEND_UP", "BEND_DW", "ANALOG_FEEL",
          "UNISON_SW", "UNISON_SIZE", "UNISON_DETN", "RND_PIT_VAL", "BEND_FINE_UP", "BEND_FINE_DW",
          "PAIR12", "PAIR34", "RING12", "RING34", "RING_OSC1", "RING_OSC2", "RING_OSC3", "RING_OSC4",
          "XMOD12_DEPTH", "XMOD34_DEPTH", "XMOD_OSC1", "XMOD_OSC2", "XMOD_OSC3", "XMOD_OSC4",
          "XMOD2_12", "XMOD2_34", "PHASE_LOCK",
          # VAP2: mono / legato / portamento
          "MONO", "LEGATO", "PORTA_SW", "PORTA_TIME"]
ENV9 = ["DEPTH", "T1", "T2", "T3", "T4", "L0", "L1", "L2", "L3", "L4"]
# an LFO: ... its depths to pitch (PIT), the filter's cutoff (FLT), the level (AMP) and the pan
LFOF = ["FORM", "RATE", "SYNC", "NOTE", "DELAY", "FADE", "FADE_MODE", "KEY_TRIG", "OFST", "PIT", "FLT", "AMP",
        "PAN", "PHASE_POS", "DETN", "NSTEPS", "STEP_MAX"] + [f"STEP{i}" for i in range(16)]
PARTIAL = (["INCL", "OSC_KIND", "VA_FORM", "PW", "PWM_DEPTH", "SSAW_DETUNE", "FAT", "OSC_ATT", "WAV_GAIN",
            "PIT_CRS", "PIT_FINE", "PIT_RND", "RX_BEND",
            "LEVEL", "PAN", "PAN_RND", "LEVEL_VSENS", "RX_EXPR", "RX_HOLD",
            "FMODE", "SVF_TYPE", "CUTOFF", "RESO", "CUTOFF_KF", "CUTOFF_VSENS", "CUTOFF_KF_BP", "POLES",
            "VCF_TYPE", "HPF_CUTOFF", "VCF_GC", "ADSR"]
           + [f"PENV_{k}" for k in ENV9] + [f"FENV_{k}" for k in ENV9]
           + ["AENV_T1", "AENV_T2", "AENV_T3", "AENV_T4", "AENV_L1", "AENV_L2", "AENV_L3"]
           + ["EQ_SW", "EQ_LO_GAIN", "EQ_LO_FREQ", "EQ_MID_GAIN", "EQ_MID_FREQ", "EQ_MID_Q", "EQ_HI_GAIN",
              "EQ_HI_FREQ"]
           + ["DLY_MODE", "DLY_SYNC", "DLY_NOTE", "DLY_TIME"]
           + ["RANGE", "KRANGE_LO", "KRANGE_UP", "KFADE_LO", "KFADE_UP", "VRANGE_LO", "VRANGE_UP", "VFADE_LO",
              "VFADE_UP"]
           + [f"LFO1_{k}" for k in LFOF] + [f"LFO2_{k}" for k in LFOF]
           + [f"MX{c}_{k}" for c in range(1, 5) for k in ("SRC", "DST1", "DST2", "DST3", "DST4",
                                                          "SENS1", "SENS2", "SENS3", "SENS4")])
# VARIA's MFX: one effect a patch, on its part's sound (varia_module.c, engine/va_mfx.c). Each type: its name and up to
# six parameters (name, low, high, default, unit). The stored values are the parameters' own (int16 here; int8 in a
# VAZ record's 'M' trailer: every range fits -128..127). Units: the screen's (engine/va_mfx.c mfx_fmt)
MFX = ["MFX_TYPE", "MFX_P1", "MFX_P2", "MFX_P3", "MFX_P4", "MFX_P5", "MFX_P6", "MFX_RSV"]
MFX_TYPES = [
    ("THRU", []),
    ("DRIVE", [("DRIVE", 0, 127, 64, "INT"), ("TONE", 0, 127, 80, "INT"), ("LEVEL", 0, 127, 90, "INT"),
               ("CURVE", 0, 2, 0, "CURVE"), ("MIX", 0, 127, 127, "PCT")]),
    ("PHASER", [("RATE", 0, 127, 40, "RATE"), ("DEPTH", 0, 127, 90, "INT"), ("RESO", 0, 127, 60, "INT"),
                ("SYNC", 0, 23, 0, "SYNC"), ("MANUAL", 0, 127, 64, "PHZ"), ("MIX", 0, 127, 64, "PCT")]),
    ("CHORUS", [("RATE", 0, 127, 50, "RATE"), ("DEPTH", 0, 127, 60, "INT"), ("MIX", 0, 127, 64, "PCT"),
                ("SYNC", 0, 23, 0, "SYNC"), ("DELAY", 0, 127, 40, "CMS"), ("WIDTH", 0, 127, 127, "INT")]),
    ("ENSEMBLE", [("RATE", 0, 127, 53, "RATE"), ("DEPTH", 0, 127, 70, "INT"), ("MIX", 0, 127, 80, "PCT"),
                  ("SHIMMR", 0, 127, 50, "INT"), ("SPREAD", 0, 127, 100, "INT")]),
    ("FLANGER", [("RATE", 0, 127, 24, "RATE"), ("DEPTH", 0, 127, 80, "INT"), ("FEEDBK", -63, 63, 40, "SIGN"),
                 ("SYNC", 0, 23, 0, "SYNC"), ("MANUAL", 0, 127, 30, "FMS"), ("MIX", 0, 127, 64, "PCT")]),
    ("TREMOLO", [("RATE", 0, 127, 96, "RATE"), ("DEPTH", 0, 127, 80, "INT"), ("SHAPE", 0, 3, 0, "SHAPE"),
                 ("SYNC", 0, 23, 0, "SYNC")]),
    ("AUTOPAN", [("RATE", 0, 127, 64, "RATE"), ("DEPTH", 0, 127, 100, "INT"), ("SHAPE", 0, 3, 0, "SHAPE"),
                 ("SYNC", 0, 23, 0, "SYNC")]),
    ("CRUSH", [("BITS", 3, 16, 8, "BITS"), ("DOWN", 1, 48, 4, "SRATE"), ("MIX", 0, 127, 127, "PCT"),
               ("TONE", 0, 127, 127, "INT")]),
    ("RINGMOD", [("FREQ", 0, 127, 64, "RFREQ"), ("MIX", 0, 127, 100, "PCT"), ("TRACK", 0, 1, 0, "ONOFF")]),
]
MFX_UNITS = ["INT", "PCT", "SIGN", "RATE", "SYNC", "PHZ", "CMS", "FMS", "CURVE", "SHAPE", "BITS", "SRATE", "RFREQ",
             "ONOFF"]


def mfx_fields(kind, **params):
    """the MFX fields (len(MFX)) of a type by name, its defaults with these parameters (by name) changed"""
    names = [t for t, _ in MFX_TYPES]
    t = names.index(kind)
    out = [t] + [0] * (len(MFX) - 1)
    ps = MFX_TYPES[t][1]
    for i, (n, lo, hi, d, _) in enumerate(ps):
        v = params.pop(n, d)
        if not lo <= v <= hi:
            raise ValueError(f"{kind} {n}: {v} not in {lo}..{hi}")
        out[1 + i] = v
    if params:
        raise ValueError(f"{kind}: no parameter {', '.join(params)}")
    return out


MAGIC = b"VAP3"
MAGIC_V2 = b"VAP2"                                  # without the MFX fields (len(MFX) fewer): MFX off
MAGIC_V1 = b"VAP1"                                  # also without MONO .. PORTA_TIME (4 fields fewer)
SIZE = 4 + 16 + 2 * (len(COMMON) + 4 * len(PARTIAL) + len(MFX))
SIZE_V2 = SIZE - 2 * len(MFX)


def values(vap):
    """a .vap's fields (every one, VAP3's), whatever its version"""
    vals = list(struct.unpack(f"<{len(vap[20:]) // 2}h", vap[20:]))
    if vap[:4] == MAGIC_V1:
        vals = vals[:len(COMMON) - 4] + [0, 0, 0, 0] + vals[len(COMMON) - 4:]
    elif vap[:4] not in (MAGIC, MAGIC_V2):
        raise ValueError("not a .vap")
    if vap[:4] != MAGIC:
        vals += [0] * len(MFX)
    return vals


def header():
    h = ["/* SPDX-License-Identifier: GPL-3.0-only */",
         "/* Generated by tools/vapatch.py header - do not edit. The compact patch: raw parameter values. */",
         "#ifndef VA_PATCH_H", "#define VA_PATCH_H", "#include <stdint.h>", ""]
    h.append("enum {" + ", ".join(f"VC_{k}" for k in COMMON) + ", VC_N};")
    h.append("enum {" + ", ".join(f"VP_{k}" for k in PARTIAL) + ", VP_N};")
    h.append("enum {" + ", ".join(f"VX_{k}" for k in MFX) + ", VX_N};             /* VARIA's MFX (its own) */")
    h.append("#define VP_LFO2_OFS (VP_LFO2_FORM - VP_LFO1_FORM)")
    h.append("#define VP_MX_STRIDE (VP_MX2_SRC - VP_MX1_SRC)")
    h.append(f"#define VA_MX_X0 {MX_X0}                             /* a destination the engine does not model: VA_MX_X0 + its index */")
    h.append("#define VA_MX_XNAMES " + ", ".join(f'"{n}"' for n in MX_XDSTS))
    h.append(f"#define VA_MX_XN {len(MX_XDSTS)}")
    h.append(f"#define VA_PATCH_BYTES {SIZE}")
    h.append(f"#define VA_PATCH_BYTES_V2 {SIZE_V2}                 /* a VAP2: no MFX fields */")
    h.append("typedef struct { char magic[4]; char name[16]; int16_t c[VC_N]; int16_t p[4][VP_N]; int16_t x[VX_N]; } va_patch_t;")
    h.append("/* the MFX types: names, and each one's parameters {name, low, high, default, unit} (MU_: engine/va_mfx.h) */")
    h.append(f"#define VA_MFX_N {len(MFX_TYPES)}")
    h.append("#define VA_MFX_NAMES " + ", ".join(f'"{t}"' for t, _ in MFX_TYPES))
    h.append("#define VA_MFX_UNITS " + ", ".join(f"MU_{u}" for u in MFX_UNITS))
    rows = []
    for _, ps in MFX_TYPES:
        cells = [f'{{"{n}", {lo}, {hi}, {d}, MU_{u}}}' for n, lo, hi, d, u in ps]
        cells += ['{"", 0, 0, 0, MU_INT}'] * (6 - len(ps))
        rows.append("    {" + ", ".join(cells) + "}")
    h.append("#define VA_MFX_PARAMS { \\\n" + ", \\\n".join(rows) + "}")
    h += ["", "#endif", ""]
    (ROOT / "engine/va_patch.h").write_text("\n".join(h))


def show(vap):
    """a .vap's name and its fields that are not 0, common then partial by partial"""
    nc, np_ = len(COMMON), len(PARTIAL)
    vals = values(vap)
    out = [vap[4:20].decode("ascii", "replace").strip()]
    out.append("  " + " ".join(f"{k}={v}" for k, v in zip(COMMON, vals[:nc]) if v))
    for n in range(4):
        p = vals[nc + n * np_: nc + (n + 1) * np_]
        if p[0]:
            out.append(f"  partial {n + 1}: " + " ".join(f"{k}={v}" for k, v in zip(PARTIAL, p) if v))
    x = vals[nc + 4 * np_:]
    if x[0]:
        t, ps = MFX_TYPES[x[0]] if 0 < x[0] < len(MFX_TYPES) else (f"?{x[0]}", [])
        out.append(f"  mfx {t}: " + " ".join(f"{p[0]}={v}" for p, v in zip(ps, x[1:])))
    return "\n".join(out)


def main(argv):
    if argv[:1] == ["header"]:
        header()
        print(f"engine/va_patch.h: {len(COMMON)} common + 4 x {len(PARTIAL)} partial + {len(MFX)} MFX fields, {SIZE} bytes")
    elif argv[:1] == ["mfx-json"]:
        import json
        print(json.dumps({"fields": MFX, "units": MFX_UNITS, "types": [[t, [list(p) for p in ps]] for t, ps in MFX_TYPES]}))
    elif argv[:1] == ["show"] and len(argv) > 1:
        for f in argv[1:]:
            print(show(Path(f).read_bytes()))
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main(sys.argv[1:])
